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
- **Consensus (v2)**: a leader signs one offer (`PushOfferREQ`) for a base and
  epoch; validators execute it and sign `ValidateBlockRSP`; a >67% aggregate is
  `ValidateBlockCERT`, which finalizes the block. If no block certificate can
  be formed, a complete no-quorum proof plus `AbortTargetCERT` commits the
  empty transition. See [CONSENSUS-V2.md](CONSENSUS-V2.md).
- **Blocks**: an offer carries references (heartbeat and transaction collection
  hash), not transaction bodies; bodies are one content-addressed object.
- **Certificates**: each block certificate commits to its predecessor
  certificate (`hb.head_cert_hash`) and to the state root, so the protocol keeps
  two hash-linked chains — state and certificates.
- **Keys**: nodes register BLS and Ed25519 keys with proof of possession; keys
  can be added as versions, and a certificate names the version it used.
- **Catch-up**: a node that is behind verifies a certificate against its own
  node list and follows it.
- **Persistence**: state and content-addressed objects are separate stores; the
  cache holds what can be lost, the state store is what gets snapshotted.

## Building and tests

- Build: CMake, as used by the project (`src/build`), producing `bin/mtjs`.
- TypeScript contracts/tests: `cd src/js/tsi && ./r.sh` and
  `cd src/js/ts && ./r.sh`.
- Tests: `~/mtjs/src/js/ts/dist/pipeline.sh` (it creates `$HOME/mtjs-regress`).
  `pipeline.sh --suite full|storage|byz|all`; Ctrl-C kills the test and cluster.
  See [AGENTS.md](AGENTS.md) and [docs/grain/quickstart.md](docs/grain/quickstart.md).
- The 100k-ticket scenario passes; the all-in-one 10-node test harness reaches
  7–9 GB RSS under that load, so production/testnet hosts run one node process
  per host. See [docs/grain/testnet.md](docs/grain/testnet.md).
- Keys and genesis are **not** in git (`keys_test.json`); see
  [AGENTS.md](AGENTS.md).

## Repository layout

- `src/js/bc_tools/` — content-addressed objects, the granular tree, messages,
  certificates, key helpers;
- `src/js/grain/node/` — the node service: rounds, offers, certificates, commit,
  sync, catch-up;
- `src/js/jsi/` — the JavaScript contract interpreter and its gas/tick limits;
- `src/js/ts/` — TypeScript tests and the test harness;
- `src/mt/` — MTJS core: event loop, timers, listeners, RocksDB wrapper;
- `src/qjsi/` — patched QuickJS.

## Documentation

- [DOCS.md](DOCS.md) — the index of all documents.
- [CONSENSUS-V2.md](CONSENSUS-V2.md) — active consensus.
- [CONSENSUS.md](CONSENSUS.md) — core protocol details (keys, PoP, certificate
  chain, storage, catch-up); its old `BlockStart`/`PushOffer` flow is superseded
  by [CONSENSUS-V2.md](CONSENSUS-V2.md).
- [docs/grain/contracts-dev.md](docs/grain/contracts-dev.md) — contract
  development.
- [docs/grain/testnet.md](docs/grain/testnet.md) — real-host testnet
  architecture (home nodes behind a VPS SSH tunnel).
- [docs/grain/quickstart.md](docs/grain/quickstart.md) — local development
  quickstart.
- [docs/grain/faucet.md](docs/grain/faucet.md) — faucet RPC design.
- [docs/grain/recovery.md](docs/grain/recovery.md) — round recovery after node outages (per-height infinite slots, HB-based catch-up, BlockCERT maps and separate-process test).
- [GRAIN.md](GRAIN.md) — what Grain is (EN) / [GRAIN-ru.md](GRAIN-ru.md) (RU).
- [GRAIN-trust-en.md](GRAIN-trust-en.md) — the business case.
- [AGENTS.md](AGENTS.md) — how work is done here: build, conventions, lessons
  learned, technical debt, rules for agents.
- [docs/legacy/README.md](docs/legacy/README.md) — archived obsolete documents.

## Status

The node runs a stable 10-node test cluster; the active consensus is v2.
Closed-testnet preparation is in progress. Known blockers are tracked in
[AGENTS.md](AGENTS.md) and [CONSENSUS-V2.md](CONSENSUS-V2.md): full durable
round recovery (basic get-round fetch and test are in place), leader-equivocation
slashing, committee/meta migration to the previous certificate, old-handler
removal, and P1 network/deserialization hardening.
