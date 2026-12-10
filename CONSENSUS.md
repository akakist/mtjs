# CONSENSUS.md — MTJS consensus

> **Living document.** When the scheme changes, this changes too. It describes what
> actually runs in the `new_consensus` branch, not the old subblock model.

## 1. Idea

**One offer = one block.**

- The committee executes the offer and produces the new state.
- Everyone else does not execute: they apply the diffs (attachment) and verify the root.
- The leader only proposes the offer and collects certificates.
- **Finality is collected by the nodes themselves**: each node broadcasts its own
  signature over `BlockInfo` and aggregates the quorum locally. After the offer
  certificate the leader is out of the finality path.

## 2. Terms

- **Epoch** — block number. Grows by one with every accepted block.
- **Round** — an attempt to build a block on the same base:
  `round = (now − previous block timestamp) / ROUND_DURATION`, `ROUND_DURATION = 5s`.
  A new round means starting over from the same `prev_root`.
- **Base (`prev_root`)** — the state root the block is built on.
- **Committee** — deterministic node set for the epoch (see §3).
- **Leader** — `committee_vne[round % n]`. In normal operation round = 0, so the
  leader is stable; rotation kicks in only when block production stalls.
- **Fold** — recomputing the root from the tree (`proceed_merkle_on_transaction_pool_hashers`).

## 3. Committee and leader

The committee is derived from state, deterministically:

1. filter: `enabled && active && stake >= minstake`;
2. pseudo-random order: `blake2b(node_id + prev_root)` (the round is **not** part of
   the salt — otherwise the membership, not just the order, would change every round);
3. the first `validator_count = live * validator_count_percent / 100` entries form the committee.

Leader — `committee_vne[round % n]`. Since `round` advances with the clock, a dead
leader blocks at most one round: the next `TIMER_BLOCK_START` tick calls
`getMetaFull()` again and picks a new leader.

## 4. Flow

```
leader:
  BlockStartREQ (hb: epoch, round, prev_root) ──► all nodes
        ◄── BlockStartRSP (signature over hb_hash) — from nodes whose prev_root matches
  [ 67% of signatures ] ──► BlockStartCERT

  PushOfferREQ (tx bodies + BlockStartCERT) ──► committee
        ◄── PushOfferRSP
  [ 67% ] ──► PushOfferCERT  (built ONCE, no upgrades)
  PushOfferCERT ──► all nodes

all nodes:
  committee: executes the offer → BlockInfo → BlockDiffValidateREQ (attachment) + ValidateBlockRSP
  non-committee: applies the attachment using the cert → ValidateBlockRSP for the same BlockInfo

each node:
  accumulates ValidateBlockRSP → quorum_committe and quorum_all
  once quorum_all > 67% → applies the block and commits the state
```

## 5. Objects

### BlockInfo — signed by every node

| Field | Meaning |
|---|---|
| `new_root_hash1` | root after execution |
| `att_data_hash` | attachment (diffs) hash |
| `offer_hash` | offer (tx set) hash |
| `offer_cert_hash` | hash of `PushOfferCERT` — pins **who** signed the offer (rewards, slashing) |
| `prev_root` | base the block is built on |
| `heart_beat` | epoch, round, `block_timestamp`, leader |

### Three certificates

| Cert | Signs | Proves |
|---|---|---|
| `BlockStartCERT` | `hb_hash` | epoch E starts on root R |
| `PushOfferCERT` | `offer_hash` | the offer is canonical (once, no upgrades) |
| `ValidateBlockCERT` | `blockInfo` | the block was accepted by a quorum, root = `new_root_hash1` |

`ValidateBlockCERT` is self-contained: it embeds `BlockInfo` with `hb`, so epoch, base,
result and signatures live in one object.

## 6. Quorums

- **`quorum_committe`** — 67% of committee stake.
- **`quorum_all`** — 67% of **all** nodes stake. This is the finality threshold.

Stakes are taken from the verifying node state. Because signatures are real and honest
nodes sign only one block per height, any two passing quorums must intersect — two
different final blocks at the same height are impossible.

## 7. Determinism — the core rules

Execution must be a pure function of `(state at prev_root, offer, hb)`.

1. **`db_to_save_Z` is cleared** before execution; otherwise diffs depend on node history.
2. **Base check**: fold the tree and compare with `prev_root`. On mismatch, reload the
   root granule `""` (its hash is verified against `prev_root`). If that still fails —
   **do not execute**, go to sync.
3. **Nothing local leaks into execution**: `prev_block->node_validators` is not used.
   Rewards and activity are derived from the deterministic committee / the offer cert.
4. **One execution per `(prev_root, round)`**: `processed` flag; a repeated
   `PushOfferCERT` never re-executes the block.
5. **Every validator broadcasts the attachment** (per-node dedup by hash) — losing one
   message must not block the others.
6. **A missing attachment is not an error**: skip and wait, data will arrive from other
   validators.

## 8. Rewards

Source is the **offer certificate**, not the committee at large:

```
pay = { signers of PushOfferCERT } ∩ committee
shares — pro-rata by stake from state
```

The cert is pinned by `BlockInfo.offer_cert_hash`, so the set is identical on every node.
If `pay` is empty — fall back to the committee with a log line.

## 9. Vote admission (protocol-level ACL)

The broadcast tree includes **all** nodes, including new and small ones: they must keep
receiving messages and stay in the loop.

The filter lives in exactly one place, `add_accepted`:

```
if signer stake (from state) < minstake → the signature is NOT included in the cert
```

Hence an unknown node has stake 0 and never enters a cert; spam registrations buy neither
weight nor a slot in a cert. Real stake is required to matter.

## 10. Catch-up

`ValidateBlockCERT` is sufficient: it embeds `BlockInfo` with `hb`.

1. Obtain the cert (from a peer or from a broadcast).
2. Verify it against the **own** state: signatures of all signers plus quorum over known
   stakes (`verify_block_cert`).
3. If the epoch is higher — fetch the state (granules) for `new_root_hash1`.
4. Fold the copied state and compare with `new_root_hash1` from the cert.
5. Match — step accepted; mismatch — another peer or a full sync.

Limitation: if the cert contains a signer unknown to the node old state, the aggregate
cannot be verified. Options: a node registry with its root committed in the signed block,
or the rule "unknown = weight 0".

`GetPrevBlockREQ/RSP` already exists, but **nothing initiates the request** yet, so
catch-up does not start automatically.

## 11. Slashing (planned)

Evidence — two different signatures by the same node at the same height:

- two different `BlockInfo` (block equivocation),
- two different `hb` (round equivocation),
- two different `offer_hash` (offer equivocation).

Punishment — an operation in the next block based on the previous block evidence.
Not implemented yet: safety relies on the 2/3 threshold and on honest nodes never signing
two blocks at the same height.

## 12. Storage

- State — the merkle tree (granules).
- Certs and `BlockInfo` — **side data**, never inside the tree: otherwise execution would
  depend on them again and roots would diverge.
- Keyed by object hash; plus an `epoch → {blockstart, offer, blockinfo}` index.
- Retention — at least the slashing window.

## 13. Known limitations

- Catch-up is not automated (no request initiator yet).
- Slashing is not implemented.
- The round is derived from the local clock: with large clock skew nodes may disagree on
  who the leader is.
- The node registry root (`nodes_root`) is not in the block — hence the catch-up
  limitation with unknown signers.
