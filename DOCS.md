# Docs index

## Start here

- **[README.md](README.md)** — project overview, build, tests, status.
- **[docs/grain/quickstart.md](docs/grain/quickstart.md)** — local build and
  test run.
- **[docs/grain/testnet.md](docs/grain/testnet.md)** — real-host testnet
  architecture (home nodes + VPS reverse SSH tunnels), host requirements and
  deployment notes.
- **[AGENTS.md](AGENTS.md)** — build/test commands, conventions, technical
  debt and working rules.

## Consensus and protocol

- **[CONSENSUS-V2.md](CONSENSUS-V2.md)** — active v2 protocol: leader-signed
  offer, `ValidateBlockRSP`/`ValidateBlockCERT`, no-quorum abort, slashing,
  open items.
- **[CONSENSUS.md](CONSENSUS.md)** — core protocol details (determinism,
  certificates, catch-up, storage, node keys and PoP). Its old
  `BlockStart`/`PushOffer` flow is superseded by `CONSENSUS-V2.md`.
- **[docs/grain/recovery.md](docs/grain/recovery.md)** — round recovery
  (per-height infinite slots, periodic PushOffer/BlockCERT, HB/head-cert catch-up) after node
  outages/partitions, plus remaining gaps and the separate-process recovery test.

## Contracts and clients

- **[docs/grain/contracts-dev.md](docs/grain/contracts-dev.md)** — current
  contract development guide (`registerMethod`/`registerView`/`registerQuery`,
  granules, gas/value, TypeScript types).
- **[docs/grain/scripts.md](docs/grain/scripts.md)** — `mtjs` client scripts,
  HTTP/chunked streaming and events.
- **[docs/grain/faucet.md](docs/grain/faucet.md)** — faucet RPC design.
- **[docs/grain/light-node.md](docs/grain/light-node.md)** — light-node mode.
- **[docs/grain/streams.md](docs/grain/streams.md)** — streams.
- **[docs/grain/gc.md](docs/grain/gc.md)** — TTL/GC and compaction.
- **[docs/grain/megatron.md](docs/grain/megatron.md)** — Megatron notes.

## MTJS runtime

- **[docs/mtjs/common.md](docs/mtjs/common.md)** — common runtime notes.
- **[docs/mtjs/http.md](docs/mtjs/http.md)** — HTTP server.
- **[docs/mtjs/telnet.md](docs/mtjs/telnet.md)** — telnet.
- **[docs/mtjs/rpc.md](docs/mtjs/rpc.md)** — internal MTJS/Megatron RPC (not
  the public node client API).

## Product/business

- **[GRAIN.md](GRAIN.md)** — what Grain is (EN); **[GRAIN-ru.md](GRAIN-ru.md)**
  (RU).
- **[GRAIN-trust-en.md](GRAIN-trust-en.md)** / **[GRAIN-trust-ru.md](GRAIN-trust-ru.md)**
  — business case.
- **[GRAIN-inet-en.md](GRAIN-inet-en.md)** / **[GRAIN-inet-ru.md](GRAIN-inet-ru.md)**
  — light nodes and granules.
- **[Grain-bl.md](Grain-bl.md)** / **[Grain-bl-ru.md](Grain-bl-ru.md)** —
  distributed commerce notes.

## Legacy

- **[docs/legacy/README.md](docs/legacy/README.md)** — archived obsolete docs
  (old Russian consensus notes, old JSI runner/contracts guide, old README).
