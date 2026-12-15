# GRAIN

**GRAIN is a blockchain node built on the MTJS JavaScript runtime.**

It is a deterministic state machine whose whole state is stored as a granular
Merkle tree. A block is a state transition: a set of transactions executed
deterministically, an attachment with the resulting state diff, a quorum
certificate over the block, and the content-addressed objects those certificates
reference. Every node executes the same inputs and reaches the same state root.

## What it does

- **State**: a granular Merkle tree; granules are content-addressed, so equal
  subtrees are shared and every state has a stable root hash.
- **Consensus**: a committee selected by stake. Rounds start from a leader
  heartbeat, block-start and offer certificates are collected from the committee
  and verified by quorum (>67% of stake); completion is slot-free.
- **Blocks**: an offer is two references (block-start certificate and a
  transaction collection), not a bundle of bodies; bodies are one
  content-addressed object.
- **Certificates**: each block certificate commits to its predecessor
  certificate (`hb.head_cert_hash`) and to the state root, so the protocol keeps
  two hash-linked chains — state and certificates.
- **Keys**: nodes register BLS and Ed25519 keys with a proof of possession; keys
  can be added as versions, and a certificate names the version it used.
- **Catch-up**: a node that is behind verifies a certificate against its own
  node list and follows it.
- **Persistence**: state and content-addressed objects are separate stores; the
  cache holds what can be lost, the state store is what gets snapshotted.

## Performance (measured on a 10-node test cluster)

- ~150 ms per block, ~60 transactions per block (~3 blocks/s);
- ~400 transactions per second sustained with a continuous transaction stream;
- blocks, votes and attachments stay stable under load, no forks and no stalls
  in a 4000-block soak.

The test cluster and the load generator are part of the repository
(`b_test-node.ts`, `b_test-flood.ts`, `chk-*.ts`).

## Repository layout

- `src/js/bc_tools/` — content-addressed objects, the granular tree, messages,
  certificates, key helpers;
- `src/js/grain/node/` — the node service: rounds, offers, certificates, commit,
  sync, catch-up;
- `src/js/jsi/` — the JavaScript contract interpreter and its gas/tick limits;
- `src/js/ts/` — TypeScript tests and the test harness;
- `src/mt/` — MTJS core: event loop, timers, listeners, RocksDB wrapper;
- `src/qjsi/` — patched QuickJS.

## Building and running

- Build: CMake, as used by the project (`src/build`), producing `bin/mtjs`.
- Tests: the cluster runs via the `b_test-*.js` scripts in `src/js/ts/dist`
  (`./r.sh` rebuilds TypeScript; see `AGENTS.md` for the exact commands).
- Keys and genesis are **not** in git (`keys_test.json`); see `AGENTS.md`.

## Documentation

- [DOCS.md](DOCS.md) — the index of all documents.
- [GRAIN.md](GRAIN.md) — what Grain is (EN) / [GRAIN-ru.md](GRAIN-ru.md) (RU).
- [GRAIN-trust-en.md](GRAIN-trust-en.md) — the business case: trust as a cost,
  why an ordinary database is not enough, what an honest business gains.
- [CONSENSUS.md](CONSENSUS.md) — the protocol in detail (objects, quorums,
  votes, commit, catch-up, key versions, trade-offs).
- [AGENTS.md](AGENTS.md) — how work is done here: build, conventions, lessons
  learned, technical debt, rules for agents.

## Status

The node runs a stable 10-node cluster under a continuous load. Known gaps and
the roadmap (proof of possession, deserialization limits, key-version policy,
slashing, history service) are tracked in [AGENTS.md](AGENTS.md).
