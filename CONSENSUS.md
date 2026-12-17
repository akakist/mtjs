> **Status:** the target protocol has moved to [`CONSENSUS-V2.md`](CONSENSUS-V2.md):
> leader-signed offer, one block vote (`ValidateBlockRSP`), abort by a complete
> no-quorum proof, no `BlockStartCERT` / `PushOfferCERT`. The text below is the
> previous spec and is kept for migration reference.
>
# CONSENSUS.md — MTJS consensus

The active flow is [CONSENSUS-V2.md](CONSENSUS-V2.md). The sections below on
determinism, signing/admission, storage, node set/keys, key versions and proof
of possession, certificate chain and catch-up remain the reference for those
mechanisms. Sections 4–10 describe the old `BlockStart`/`PushOffer` flow and
are legacy.

## 1. Idea

One offer = one block. A round has exactly one leader, one heartbeat (hb),
one offer and one block. Block completion is **not tied to the slot**: votes
accumulate per `BlockInfo` and the block commits whenever a stake quorum is
reached, even after the round has changed.

## 2. Terms

- **slot / round** — a leader's turn to propose a block. Round number is
  derived from wall clock: `(now - prev_block_timestamp) / ROUND_DURATION`.
- **base** — state root the block is built on (`hb.prev_root_hash_1`).
- **hb** — `HeartBeatREQ`: the leader's proposal of a round. Contains base,
  epoch, round, leader. Identified by `hb_hash`.
- **TxCollection** — the set of transaction bodies for a round, identified
  by its content hash. It carries no round binding: it is pure content.
- **offer** — the leader's proposal of a block: references `hb` and the tx
  collection. Identified by `offer_hash`.
- **BlockInfo** — the result of executing an offer: base, new root,
  `att_hash`, `offer_hash`, `hb`. Identified by its own hash.
- **certificate** — a quorum of signatures over one object.
- **pending** — a block we have already executed/applied but not committed.

## 3. Committee and leader

The committee is derived deterministically from state: nodes with
`enabled && active && stake >= minstake`, ordered by
`blake2b(node_id + prev_root)`; the first
`validator_count = live * validator_count_percent / 100` are members.
The leader of round `r` is `committee[r % n]`.

The leader is **only the proposer**. Whether a node signs anything is
decided locally (see §8). Whether a round is legitimate is proven by the
`BlockStartCERT` (§6), not by a node's local committee view: a node that has
not committed may compute a different committee and must not use that as an
acceptance criterion.

## 4. Round flow

```
1. leader: hb {prev_root, epoch, round, leader}      -> BlockStartREQ (all)
2. window: nodes answer BlockStartRSP and push their txs (GetTxRSP)
3. leader: quorum of RSP -> BlockStartCERT           -> all nodes
4. leader: collects tx set -> TxCollection           -> validators only
5. leader: PushOffer {blockStartCERT_hash, txs_hash} -> all nodes
6. nodes with the bodies and a valid base             -> PushOfferRSP
7. leader: quorum of RSP -> PushOfferCERT            -> all nodes
8. execution (only after PushOfferCERT, once per hb)
9. ValidateBlockRSP votes; quorum of votes -> commit
```

Notes:

- The tx collection window **is** the BlockStart phase, therefore the tx set
  cannot be committed to in the hb; the offer references the collection.
- `BlockStartCERT` is broadcast to all nodes, not carried inside the offer.
- `PushOffer` is broadcast to all nodes; the bodies go only to validators.
- A node replies `PushOfferRSP` when it has both the offer and the
  TxCollection, whichever arrives last. The reply is idempotent.
- A certificate with an empty signature set is not a certificate: it must not
  be hashed, broadcast or accepted.

## 5. Objects

### HeartBeatREQ
`prev_root_hash_1`, `new_epoch`, `block_timestamp`, `round`, `leader`.
Immutable, cached by `hb_hash`. Every received hb is cached, regardless of
whether we decide to sign it.

### BlockStartCERT
Aggregate signature over `hb_hash`. Broadcast to all nodes.

### PushOfferREQ
`blockStartCERT_hash`, `txs_hash`. References only; bodies live in
`TxCollection`.

### TxCollection
Transaction bodies. Cached by content hash, verified by recomputing the
merkle root over tx hashes.

### PushOfferCERT
Signature over `offer_hash`. Its quorum form means "the committee has the
bodies and is ready to execute".

### BlockInfo
`new_root`, `att_data_hash`, `offer_hash`, `heart_beat`, `offer_cert_hash`.
Signed by every node that validates it. Self-contained: it carries the base
(`heart_beat.prev_root_hash_1`), so a vote can be checked without the offer.

## 6. Quorums

- **BlockStartCERT** — quorum of BlockStartRSP over `hb_hash`. Proves the
  round is legitimate.
- **PushOfferCERT** — quorum of PushOfferRSP. Means: "the committee has the
  bodies and is ready to execute". Execution is allowed **only** after this
  cert, and only once per `hb`. This is what prevents double execution.
- **Block certificate (ValidateBlockCERT)** — quorum of ValidateBlockRSP over
  one `BlockInfo`. This is finality of the block.

Quorum is 67% of stake. A quorum requires a non-empty signer set: an empty
set can never form a quorum (and must never be hashed or broadcast).

## 7. Determinism — the core rules

- Execution is a pure function of (state at base, offer, hb).
- The state batch (`db_to_save`) belongs to one block: it is cleared at the
  start of a round's execution and after a successful commit only; base and
  state checks use a local throwaway buffer.
- The pending block keeps its **own** batch, so a later execution does not
  destroy an uncommitted result.
- Before execution the tree is folded and compared with the base; on
  mismatch the root granule is reloaded.
- Before `write_granules_batch` the presence of the `""` root granule is
  verified and its hash compared with the block's `new_root`.
- The in-memory tree is kept after commit when its fold matches the
  committed root; it is reloaded only when it does not.

## 8. Signing rules

A node signs an object only if it can validate it against its **effective
base**:

```
effective_base  <=> pending.valid ? pending.new_root : hash(granule(""))

can_validate(hb) <=> effective_base == hb.prev_root_hash_1
                     && hb.new_epoch == epoch_current() + 1
                     (empty base == genesis: valid only if we have no prev_block)

idle()           <=> no progress for IDLE_TIMEOUT (10 s)

sign(hb)         <=> can_validate(hb) && idle()
```

- `idle` is updated only on substantial progress: moving to the next tx,
  after applying diffs, after commit. Not inside a single tx.
- Nothing is signed twice: state per `hb_hash` (`hb_blocks`).
- **Double-sign protection**: a small lock `signed_base[prev_root] -> hb_hash`
  forbids signing two different hbs for the same base. Check and update must
  be in one critical section.
- Data is accepted and cached **without verification**; signatures are
  verified once, when assembling the quorum for a winning `BlockInfo`.

## 9. Vote admission

`ValidateBlockRSP` is a **proposal**, not a proof. A node accepts it if:

1. `blockInfo` and `heart_beat` are present;
2. the signer is a known node;
3. the signature over the `BlockInfo` hash verifies;
4. it is not a duplicate of `(blockInfo_hash, validator)`.

Nothing else is checked at admission: no epoch check, no base check, no
requirement to have the offer or its certificate. Otherwise a node that is
behind would reject every vote, never assemble a quorum, and could never
catch up.

Votes accumulate by `blockInfo_hash`, independent of the local round.

## 10. Block completion and committing a foreign certificate

A node may receive a certificate it did not sign. That is normal: the
certificate is verified against our own state (signers known, aggregate over
their public keys, stake over quorum). Our signature is not required.

Decision rule on a certificate for `BlockInfo` `W`:

```
a) our effective_base == W.new_root       -> local commit (we are already there)
b) our effective_base == W.prev_root      -> apply att, then commit
c) W.epoch >  our epoch                   -> catch up to W.new_root
d) W.epoch <= our epoch                   -> stale certificate, ignore
e) W.epoch == our epoch + 1 and base
   is neither of ours                      -> FORK SUSPECT, log, do not move
```

Case (a) is the common one after "did not manage to commit in time": the
block is executed in memory, the certificate arrives, and the only remaining
action is to write the pending batch and set `prev_block`.

## 11. Catch-up

Catch-up is triggered **only** by a block certificate (a quorum of votes),
never by an `hb` or a single vote. The conditions are checked in this order:

1. `pending.new_root == W.new_root` -> local commit, no network;
2. `W.prev_root == our base` -> normal path, not a catch-up;
3. `W.epoch <= our epoch` -> ignore;
4. `W.epoch == our epoch + 1` -> race, not a lag: wait for our commit or the
   next certificate;
5. otherwise -> real lag: adopt the state at `W.new_root`.

Adoption does not use attachments and does not depend on the leader:

- if our state already matches `W.new_root`, commit locally;
- otherwise walk the merkle tree from the root, requesting missing granules
  by id from any peer, verifying every granule by `hash(content) == id`, and
  finally fold the tree and compare it with `W.new_root`.

After a successful catch-up the per-round accumulators are dropped, so stale
objects cannot win a later quorum.

`sync_in_progress` is only a re-entry filter ("a sync request is in flight"),
not a node mode: it does not disable handlers.

## 12. Data cache

- All signed/immutable objects live in the data cache keyed by content hash:
  they are never overwritten and never cleared on commit.
- Mutable per-round accumulators are keyed by the hash from the message
  (`hb_hash`, `offer_hash`, `blockInfo_hash`), never by `(prev_root, round)`:
  the latter drifts with the wall clock and with our own commit.
- Eviction: by base change (everything whose `prev_root` is older than the
  current base) plus a TTL for unreferenced objects.

## 13. Double offers / slashing

The protocol does **not** prevent a leader from producing two offers on one
hb; the tx set is fixed after the hb, so this is unavoidable. It is
detectable:

- two different `PushOfferCERT`s for one `hb` (both signed by the leader),
- two different `BlockInfo`s for one base.

Nodes accept only one offer per hb; the second is stored as evidence.
Slashing for double votes is implemented (§19); double-offer and double-hb
evidence are not collected yet.

## 14. Storage

- State is stored in RocksDB granules; the root granule has key `""`.
- Block records and certificates are side data, never part of the merkle
  state.
- `last_block` stores the last committed block certificate; on startup the
  hash of the `""` granule is compared with its `new_root`.

## 15. Node set and certificate verification

Nodes stay in the merkle state. There is **no separate `NodeSet` object** and
no versioned node list: the state root already commits to the node set, and
`hb.prev_root_hash_1` / `BlockInfo.prev_root` carry that commitment.

A certificate is verified from three things only:

1. **our own node list** — names, `bls_pk` and stakes, read from our state;
2. **the signer list of the certificate** (names);
3. **the trust anchor** — `(node_id, bls_pk)` from the config.

The rules:

```
for every signer:
    known locally  -> pk from OUR state, stake from OUR state
    unknown        -> pk from a fetched map, stake unknown (contributes 0)
verify the aggregate signature over all signer keys
quorum: sum of stakes of KNOWN signers > 2/3 of our total stake
anchor: the config (node_id, bls_pk) must be among the signers
```

Two consequences matter:

- a forged list cannot help: the pk of a known node is always taken from our
  own state, and a fake pk for an unknown node cannot produce a valid
  aggregate without its secret key;
- a certificate signed by nodes we do not know yet cannot reach quorum, which
  is correct: from our point of view it is not a certificate.

If a certificate carries signers we do not know, we may fetch the minimal
object

```
map<name, bls_pk>
```

by its hash, cache it and use it only to verify the aggregate. Stakes and
trust always come from our own state and the config.

**A failed quorum is not a fork.** If the quorum does not reach 2/3 by our
view, the likely reason is that we are behind; the answer is to catch up, not
to declare the sender malicious.

### Key versions (rotation by adding keys)

A node may hold several versions of its keys. A new version is **added**, old
versions are kept and stay valid, and the **latest** version is used for
signing by default.

```
bc_node {
    bls_keys:  vector<bls_pk>     // индекс = version, последний = текущий
    ed_keys:   vector<ed_pk>
    ...
}
```

- the owner adds a key with a transaction that carries the PoP of the **new**
  key (same `msg_pop`, new `bls_pk`/`ed_pk`, plus owner signature);
- every certificate's signer list is a `map<NODE_id, key_version>`;
- the vote responses (`BlockStartRSP`, `PushOfferRSP`, `ValidateBlockRSP`) carry
  the signer's keyId; the aggregator records it in the signer list;
- verification takes the public key of `(node, version)` from the state at the
  certificate's base — not the latest one;
- the signer (a node) signs with its latest version by default; the version it
  used is what it puts into the signer list;
- old versions remain acceptable, so a mixed aggregate signed during a
  rotation still verifies; pruning old versions is a later policy decision.

Consequences:

- `vector<NODE_id>` becomes `map<NODE_id, uint32_t>` in all three
  certificates; quorum, stakes, rewards and slashing evidence take the key
  (the node) and the value (the key version);

`node_update` updates everything **except the name** (the name is the identity):

1. the node must exist by name, and the sender must be its owner;
2. if the keys are unchanged, no new version is added; if they changed, the PoP
   of the new key(s) is verified and the key is appended to the vectors
   (version = size-1);
3. `ip` and the other mutable fields are replaced as given.
- `bc_node` stores the key vectors; the existing single `bls_pk`/`ed_pk` become
  version 0.

### Trust and identity (why no certificates)

A certificate answers one question: a trusted third party vouches that a public
key belongs to an entity. The protocol does not need that role:

| certificate role | here |
|---|---|
| "key belongs to X" | the state record: `node_create` + owner signature |
| "the holder owns the key" | proof-of-possession (BLS signature by the key) |
| "you are on the right network" | the trust anchor `(node_id, bls_pk)` in the config |
| "the key is revoked" | `node_unstake` / `disable` in the state |

The node registry itself is the certificate: it lives in consensus and is
verified by everyone, instead of being issued by a centre.

Classic PKI would be harmful here:

- a CA is a single point of trust and compromise, which the model avoids;
- certificates expire in wall-clock time, while execution must be
  deterministic (no "now" inside execution);
- revocation (CRL/OCSP) needs external lookups, while verification must be a
  function of the state only;
- two sources of truth about keys would have to be kept in sync.

Certificates remain appropriate outside consensus: TLS for transport, access
to RPC or the web console, mTLS for operator connections. That is about the
channel, not about who may sign blocks.

Note on terminology: "certificate" everywhere else in this document means the
block certificate — a quorum attestation over `BlockInfo`, not an X.509
certificate. "Certificate chain" means those attestations are hash-linked.

### Proof of possession (node keys)

A node registers two keys, `bls_pk` (used in quorum certificates) and `ed_pk`
(used to sign peer messages). The transaction that registers them is signed
by the **owner**; that signature authorises the registration but says nothing
about who holds the private keys of the node itself. Without a proof of
possession a registration could carry a key crafted against other validators:
BLS aggregation is a plain sum, so `pk_attacker = g^x / pk_honest` makes a
single signature verify as if the honest key had signed too (rogue-key).

So a registration carries two additional signatures, one per node key:

```
msg_pop = "PoP|v1|" || owner || name || bls_pk_bin || ed_pk_bin
digest  = blake2b(outBuffer(msg_pop))          # strings with lengths (PSTR),
                                               # keys as decoded bytes, not hex
pop_bls = bls_sk * H(digest)                   # carried as hex in the JSON params
pop_ed  = ed_sk  * digest                      # carried as hex in the JSON params
```

Verification runs **in execution**, deterministically, before the node is
added to the state:

1. decode `pop_bls`, `pop_ed` from hex; `bls_pk` must be 48 bytes, `ed_pk`
   32 bytes;
2. `bls_pk` must deserialize to a point on G1, not be the point at infinity and
   belong to the prime-order subgroup;
3. rebuild `msg_pop` exactly as above and check
   `verify(bls_pk, pop_bls, digest)` and `verify(ed_pk, pop_ed, digest)`;
4. any failure fails the transaction, never the block.

Three signatures are therefore involved, and they answer different questions:

| signature | key | proves |
|---|---|---|
| transaction | owner ed25519 | who may register |
| `pop_bls` | node `bls_sk` | possession of the BLS key (kills rogue-key) |
| `pop_ed` | node `ed_sk` | possession of the Ed25519 key (no key squatting) |

Key rotation (`node_update_key`) repeats the same proof with the new key(s)
plus the owner's signature over `{old, new}`. The domain tag `"PoP|v1|"`
keeps these signatures from being reusable as heartbeat or certificate
signatures.

Still to implement (see AGENTS.md, P0-1): the fields, the check and the
subgroup/infinity validation.

## 16. Certificate chain

The protocol keeps two hash-linked chains:

```
state roots:  R0 -> R1 -> R2 -> ...
certificates: C0 -> C1 -> C2 -> ...
```

- `cert_n` contains a `BlockInfo` with `prev_root = R_{n-1}` and
  `new_root = R_n` — the link to the state chain;
- the `hb` inside that `BlockInfo` carries `head_cert_hash = hash(cert_{n-1})`
  — the link to the certificate chain;
- and `stake_root`, which fixes the validator set of that height.

Together these make a certificate self-describing: it says which state it
extends, which certificate it follows and which set of validators could have
signed it. A stale leader cannot silently build a round on an old state, and
two conflicting certificates at one height are immediately provable
(slashing evidence).

## 17. Head certificate transport

The hb carries only a reference, never the certificate itself:

- `HeartBeatREQ.head_cert_hash` — the leader's head at the moment it created
  the hb (32 bytes);
- the certificate is broadcast **once per head change**, cached by its hash
  **without verification** (like any other signed object);
- receivers that are behind swallow it into the cache and use it later; no
  `GetPrevBlock` exchange is required;
- comparison is by epoch:
  - `cert.epoch > ours` -> we are behind: start a sync to `cert.new_root`;
  - `cert.epoch == ours` -> nothing to do;
  - `cert.epoch < ours` -> the sender is behind: broadcast our own head
    certificate (it overrides the stale one).

Head certificates are collected per sender, and a short debounce alarm picks
the highest verified epoch (random among equals) before starting the sync.

## 18. Sync on hb

Because the head certificate already identifies the target root, the catch-up
does not request a block:

```
ALARM_SYNC_REQUIRED:
    verify every collected head cert against our own state
    pick max epoch (random among equals)
    if epoch > ours:
        sync_target = cert
        syncGetGranulesREQ(since) to one of its signers
```

When the folded root matches `sync_target.new_root`, the node adopts it:
`prev_block = sync_target`, per-round accumulators are dropped.

## 19. Slashing evidence (double vote implemented; no test yet)

A certificate is an aggregate: it proves "a quorum signed W", but individual
signatures cannot be extracted from it. Slashing therefore cannot be built
from certificates; it is built from the **individual signed votes**, which
every validator broadcasts and every node already accepts.

Three provable violations:

1. **Double vote** — two `ValidateBlockRSP` from the same validator for the
   same `(prev_root, epoch)` but different `blockInfo_hash`, both signatures
   valid.
2. **Double offer** — two `PushOfferCERT`s for one `hb` (the leader's own
   signature is on both).
3. **Double hb** — two `hb`s for one `(prev_root, round)` with different
   content, both signed by the same leader.

Evidence is a set of at least two signed objects. It is kept as side data
(never in the merkle state) and applied as an operation in a later block: the
state verifies every signature, checks that all objects are from the same
node, keyId and epoch and include at least two distinct `blockInfo_hash`, and
applies the penalty. The double-vote case is implemented: the leader collects
the conflicting `ValidateBlockRSP` votes of the same node, keyId and epoch
(there may be more than two), broadcasts a content-addressed `SlashEvidence`,
and puts its hash into `PushOfferREQ`; in execution the node's stake is
burned, the node is disabled, `slashed_epoch` is set,
`total_supply`/`total_stake` are reduced, and a `slash` emit is produced.
Double-offer and double-hb evidence are not collected yet. The implementation
has no automated test yet.

## 20. Trade-offs and open questions

Deliberate compromises, stated openly:

1. **Node set lives in the merkle state.** A separate content-addressed
   `NodeSet` object was considered and dropped: the state root already commits
   to the node set, and verification needs only the local set plus the config
   anchor. A minimal `map<name, bls_pk>` may be fetched on demand when a
   certificate carries unknown signers.
2. **Weak subjectivity stays in bootstrap only**: a new node trusts one
   `(node_id, bls_pk)` from the config. Certificates are not re-verified
   historically; verification is forward-only.
3. **Slashing is implemented for double votes only (no test yet)** (§19).
   Equivocation is provable and the double-vote penalty is applied; double
   offer/hb evidence is not collected.
4. **JS execution determinism** is verified empirically (matching inner
   merkle hashes across nodes), not proven. GC, wall clock, iteration order
   and numeric behaviour all need a written argument.
5. **`pending` is not persisted.** A node that executed but did not commit
   re-executes after a restart. Accepted cost.
6. **Two certificates at one height** are detected (`FORK SUSPECT`) but only
   logged: the response is evidence collection (§19), not yet a protocol
   action.
7. **67% quorum** follows common practice; the choice is not argued in this
   document.

Open questions:

- should `stake_root` also cover the `minstake` parameter and the committee
  size, so that committee derivation is fully reproducible from a
  certificate?
- how long should `NodeSet` retention be, and does it need to differ from
  state compaction?
- does the head certificate need to be signed by the leader separately, or is
  the quorum signature enough?

## 21. Known limitations

- head certificate broadcast is not implemented yet (reception is ready);
- slashing evidence is collected and applied for double votes (§19), but has
  no automated test yet; double offer/hb evidence is not collected;
- `NodeSet` / `stake_root` is specified but not implemented;
- migrating `l_blocks` to `hb_blocks` is in progress; votes still accumulate
  in the local `(prev_root, round)` bucket;
- `pending` (executed but uncommitted block) is not persisted separately yet;
- `hb_blocks` and TxCollections are not evicted yet (no TTL);
- merkle catch-up (granule serving by id) is not implemented;
- the tx alarm (max block size, hard deadline, reset on accepted tx) is not
  implemented.
