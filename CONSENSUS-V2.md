# CONSENSUS-V2 — leader-signed offer, one block vote, abort by no-quorum

Status: v2 active path implemented: per-height infinite slots (`<height>/hb`,
`<height>/offer`, `<height>/blockcert`, own signatures), one HB/one active
offer per height, leader Ed25519 signed offer, `HeartBeatREQ` with head-block
hash and valid head-certificate broadcast catch-up, broadcast
`ValidateBlockRSP`/`BlockCERT` maps, abort
target/evidence/offer/vote/cert, and durable own-vote fences in the infinite
cache CF. `l_blocks`, the local `RoundJournal` and the old BlockStart/GetRound
message types were removed. Remaining items are in section 5. This document
supersedes the old `BlockStartCERT` / `PushOfferCERT` flow described in
`CONSENSUS.md`; the old spec is kept for reference, not as the target flow.

Pre-testnet wire cleanup (2027-01): obsolete `BlockStart*`, `GetRoundREQ`,
`RoundJournal`, `UnlockRoundREQ`, `NodeSet`, `Integer` message types and the
deprecated `blockStartCERT_hash` / `offer_cert_hash` fields were removed.
Builds with the old IDs/fields are not wire-compatible; the testnet starts
from a fresh genesis. Any further wire removal after launch must be versioned.

## 1. Model

- A **slot/round** is a leader's turn to propose a block.
- A **base** is the state root the block is built on (`prev_root`).
- A **height/epoch** is the block number (`new_epoch`).
- A leader is **only a proposer**. It collects tx, signs one offer, and stops
  being special once the offer is published.
- There is **one block vote type**: `ValidateBlockRSP`. Its quorum is
  `ValidateBlockCERT`; that is finality.
- A split is resolved only by a complete no-quorum proof plus
  `AbortTargetCERT`. A plain leader equivocation is evidence of leader fault,
  not by itself a safe reason to commit an empty block.

The protocol is one-round:

```text
leader: tx request / tx answers (transport auth; no BLS, no cert)
leader: at half-slot finalizes tx collection
leader: PushOfferREQ (signed by leader with Ed25519)
nodes:  execute/validate -> broadcast ValidateBlockRSP
>2/3:   ValidateBlockCERT -> commit
```

The removed `BlockStartREQ/RSP/CERT`, `PushOfferRSP`, `PushOfferCERT` and
`GetRoundREQ`/`RoundJournal` types are not part of the target flow. The set of nodes that
answered the tx request is a liveness hint; it is not a quorum certificate and
must not be used as safety evidence.

### Stage certificate

There is one `ValidateBlockCERT` object with signer set and aggregate
signature. The same object is checked at two thresholds:

- **committee quorum** (stake of committee signers >67% of committee) is an
  intermediate proof. The block diff may be applied and voted on, but it is
  not final. Nodes publish and periodically repeat this proof; missing
  attachments are fetched by hash from a signer.
- **full quorum** (stake of all signers >67% of all) is finality. A valid
  full certificate commits the block.

The leader publishes `PushOfferREQ` while only offer-stage support exists; it
publishes `BlockCERT` after committee quorum. There is one active offer per
height: a conflicting offer is retained as evidence but is not executed.

## 2. Objects

### HeartBeatREQ (slot descriptor)
`prev_root_hash_1`, `new_epoch`, `block_timestamp`, `round`,
`head_block_hash`.

It is carried inside the offer and inside `BlockInfo`. It is no longer a
consensus vote: there is no `BlockStartREQ/RSP/CERT` over it. `head_block_hash`
is the hash of the previous `BlockInfo`; certificates for that block are
delivered separately and are not part of the block identity.

### PushOfferREQ
```text
hb                  HeartBeatREQ (base, epoch, round, leader, head cert)
txs_hash            hash of TxCollection
slash_evidence      vector<THASH_id> (optional)
leader              NODE_id of the signing proposer (authority for the offer)
leader_ed_key_id    version of the leader's Ed25519 key
leader_sig          Ed25519 signature over sign_hash
```

`offer_hash = H(packContent excluding leader_sig)`.
`sign_hash  = H("PushOfferREQ/v1" || offer_hash)`.
`leader_sig` is an Ed25519 signature by the leader's key version
`leader_ed_key_id` over `sign_hash`.

The offer carries only references (`hb`, `txs_hash`); tx bodies stay in
`TxCollection`. The offer is broadcast to all nodes. There is no offer vote
and no `PushOfferCERT`.

### TxCollection
Same as before: transaction bodies, content-addressed by hash. It is not
signed by the leader and is fetched/received separately.

### BlockInfo
`new_root`, `att_data_hash`, `offer_hash`, `prev_root`, `heart_beat`.

`offer_hash` is the leader offer hash for a normal block and the
`AbortTarget` hash for an abort block. `heart_beat` is copied from the offer.
BlockInfo is the object signed by `ValidateBlockRSP`.

### ValidateBlockRSP / ValidateBlockCERT
Validators sign `blockInfo->getHash()` and broadcast their votes (and repeat
their own vote while the round is active). A certificate with committee
quorum is a stage proof; a certificate with full quorum commits the block
immediately and advances the height. Only full certificates are accepted as
head/sync certificates.

### AbortTarget
Canonical empty target for a height:

```text
prev_root
new_epoch
new_root             result of the deterministic empty transition
head_block_hash      previous BlockInfo hash
```

It has **no leader, no round, no HB, no offer, no offer cert, no evidence**
and no abort certificate in its hash. Its hash is the abort target hash.
Any two nodes at the same base/epoch must construct the same target.

### AbortEvidence
```text
prev_root
new_epoch
block_votes          vector<ValidateBlockRSP> (complete or partial set seen)
```

The verifier computes the proof from these votes and its own validator set at
`prev_root`. No trusted `U` summary is carried; a missing/delayed vote is
always counted as uncast, never as absent.

Definitions:

- `S(h)` = stake of distinct validators that signed a block vote for
  `blockInfo_hash h`;
- `U` = stake of validators that have no block vote for this base/epoch in
  the evidence;
- `Q` = the same finality threshold as for a block certificate (>67% of
  full stake).

An abort is allowed only if, for every candidate `h`:

```text
S(h) + U < Q
```

and there is no `ValidateBlockCERT` for this base/epoch. For an offer-split
abort the evidence must contain at least two distinct `blockInfo`/offer
hashes. A delayed Byzantine vote is in `U`; if it could make `S(h) >= Q`, the
evidence is invalid.

### AbortOffer
```text
target              AbortTarget
evidence            AbortEvidence
```

No leader and no proposer signature. Any node may broadcast it. Several
`AbortOffer`s may coexist; they are variants of the same target if the target
hash is canonical.

### AbortTargetRSP
```text
target_hash
sig                 BLS signature
node_validator
key_id
```

Signs `H("AbortTargetRSP/v1" || target_hash)`. It is the only abort vote; it
is broadcast. A node may sign at most one distinct target per height. Signing
the same target through several abort offers is allowed (the signature may be
reused). A node may sign after verifying the evidence and target; if it
already signed `ValidateBlockRSP`, it may still sign only when the evidence
proves `S(h)+U<Q` (so no block certificate can exist). Once it signs an abort
target, it must not sign a new block vote for that height.

### AbortTargetCERT
```text
target              AbortTarget (contains target hash)
evidence            AbortEvidence
agg_sig             BLS aggregate of AbortTargetRSP
nodes               map<NODE_id, key_id>
```

More than 2/3 of the validators must have signed the target. This is final:
no second block-vote round over the empty block, and no leader. It is
self-contained: target, evidence and the aggregate are carried together.
Multiple certificates for the same canonical target are equivalent; any one
is accepted. Different targets at one height are a fork.

## 3. Priorities and safety invariants

1. **No double block vote.** One `ValidateBlockRSP` per `(node, key_id,
   epoch)`; a different blockInfo at the same epoch is block equivocation.
   The fact of signing is kept in an infinite cache, never only in memory.
2. **A valid `ValidateBlockCERT` wins.** Commit the block and advance the
   height. Abort offers/certificates for that old height are stale and are
   rejected. A later block certificate for that old height is a safety
   violation, not a normal transition.
3. **No abort without a complete no-quorum proof.** `S(h)+U<Q` for every
   candidate; U includes delayed/offline voters and is computed from the
   local validator set at `prev_root`. A block certificate or candidate
   `>Q` invalidates the abort evidence.
4. **One canonical abort target.** Target does not include evidence,
   certificate, votes, leader, round, or wall-clock. Different targets are
   invalid/fork.
5. **One abort target signature per height.** Multiple abort offers/certs
   okay if same target. Signing two targets is abort equivocation.
6. **Attachments.** Validators currently broadcast attachment data. A node
   applies diffs after seeing a `ValidateBlockRSP` quorum and having the
   attachment; this is still a pending/preserve-rollback step until final
   `ValidateBlockCERT`. Later only the leader may broadcast attachments, with
   fetch by hash on demand.
7. **No `l_blocks` consensus gate.** Consensus objects live in the
   per-height infinite slots; only ephemeral execution flags and rebroadcast
   timers remain in the in-memory `round_local` map. The slot cache is not the
   finality source: a full `ValidateBlockCERT` is.
8. **No BlockStart/Offer certificates.** The set of tx responders is not a
   quorum. There is no `BlockStartCERT`, no `PushOfferRSP`, no
   `PushOfferCERT`, and no `offer_cert` in rewards.

## 4. Leader role across slots

- The round leader collects tx and signs the offer. Once the offer is
  published, its role is coordination only.
- A new leader must not create a second offer for a height that already has
  an active offer: `PushOfferREQ` rejects any different offer, and a receiver
  ignores `HeartBeatREQ` once the offer exists. The new leader continues the
  existing offer via periodic rebroadcast. If it has the current HB, it reuses
  it and updates its round; if its cache is empty, the current code creates a
  fresh HB with a new timestamp. Peers that already have an HB reject it, while
  peers with an empty cache may accept it. There is no explicit local skip:
  the leader cannot distinguish "no HB exists" from "HB exists at peers"; a
  peer query or a safe timeout rule is an open issue.
- A leader creates its offer only after tx quorum. Periodic `PushOffer` is
  used before committee quorum; periodic `BlockCERT` (stage and full) after
  it. While a round is stalled, small stage objects are retransmitted
  directly to all validators to bypass a dead broadcast-tree branch.
- If no offer exists for the base and no abort was certified, the new leader
  may offer a new block subject to the active-offer/target rules.
- A leader equivocation evidence is two leader-signed offers at the same
  base/epoch/round with different `offer_hash`. It is leader fault evidence;
  it does not replace no-quorum proof for abort. Leader slashing evidence is
  still an open item. `BlockCERT` maps are compared with the local map and
  only verified stronger certificates are merged; the leader-provided map is
  never trusted without signature/quorum checks.

## 5. Open / follow-up items

- Slashing evidence for block equivocation and leader equivocation; current
  `SlashEvidence` only covers `ValidateBlockRSP`.
- `leader` was removed from `HeartBeatREQ`; the offer carries its own
  `leader`.
- Attachments from leader only.
- New leader continuation uses the one-offer lock, periodic `PushOffer`/
  `BlockCERT` rebroadcast and the stalled direct retransmission fallback.
  Remaining: deterministic broadcast-tree fallback and exhaustive edge-case
  tests for leader rotation during an active round.
- Duplicate/cross-key vote records and the full durable evidence journal;
  the infinite CF currently stores the own block vote (BlockInfo) and own
  abort target, not every incoming vote.
- Copying only state DB to another node with the same validator identity is a
  risky path: durable vote fences and own signatures live in cache/infinite,
  not in state; if the old node signed the current height, the copy can
  double-sign and be slashed. The risk is narrow (old conflicting vote must
  exist while the height was not finalized without that node) but nonzero.
  If consensus is already stalled on that node and only an old snapshot is
  available, restarting it under the same key is not a safe recovery; keep it
  stopped until vote fences/cache are transferred or start with a new identity.
  See `docs/grain/recovery.md` for the safe migration path.
- A manual state DB reset must also clear the separate cache DB, otherwise
  infinite own-vote records for epoch 0 remain and fence the fresh chain.
  The test restart script now removes `db*_cache` together with state.
- Runtime tests: базовый split + double-sign + abort + slash уже есть
  (`byz/chk-byz-equivocation`, suite `byz`, 100% комитет). Остаётся:
  full split all-signed abort, 50% committee, delayed Byzantine vote,
  block-cert priority, stale abort, multiple abort targets, restart vote cache,
  sync of an abort target.
- Round recovery after node outages/partitions uses the per-height infinite
  slots, valid-certificate/head-cert catch-up, periodic offer/BlockCERT rebroadcasts,
  own-vote repetition, head-cert repetition and attachment fetch by hash. The
  local `RoundJournal` and network `GetRoundREQ`/journal fanout were removed
  together with their message types;
  the separate-process test is `pipeline.sh --suite recovery`. Requirements,
  current behavior and remaining gaps are in
  [docs/grain/recovery.md](docs/grain/recovery.md).
- Observed regression issue: `chk-resurrect.js` can reach a block whose
  `apply_diffs` root differs on non-committee nodes and then stall; this
  appears to be the pre-existing contract/diff state issue, not a consensus
  certificate failure.
