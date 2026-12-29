# GRAIN — High-Performance C++ BFT Blockchain & Actor Runtime

**GRAIN** is a deterministic, high-throughput Layer-1 blockchain node built on top of **MTJS** — a custom low-latency C++ actor/event runtime (**MT / Megatron**) with an embedded deterministic QuickJS execution engine.

Designed with a strict **data-oriented, zero-overhead C++** philosophy (custom intrusive reference counting, bespoke synchronization primitives, tickless timers, and zero-copy event passing), GRAIN eliminates traditional runtime bottlenecks while maintaining strong cryptographic finality and modular extensibility.

---

## Core Architecture & Engineering Highlights

### 1. MT / MTJS Core Runtime (`src/mt/`)
* **Share-Nothing Actor Architecture:** Each service runs in its own dedicated thread with isolated state and local event queues, eliminating lock contention on business logic.
* **Intrusive Memory Management:** Custom intrusive smart pointers eliminate heap-allocated control blocks and achieve **~3x faster construction/copy performance** than `std::shared_ptr`, while supporting effortless re-acquisition from raw pointers (`this`) without `enable_shared_from_this` boilerplate and frictionless polymorphic casting across class hierarchies.
* **Custom Synchronization & Tickless Timers:** Bespoke mutex primitives paired with a `CLOCK_MONOTONIC` `timed_wait` timer service that dynamically recalculates wakeup deadlines with zero idle CPU overhead.
* **Symmetric Source-Routed Binary RPC (`backroute`):** Seamless local-to-remote event routing. Any C++ class can act as an event endpoint; requests carry a return route stack, allowing responses from remote nodes to traverse back to the exact originating object without global callback tables.
* **Modular Service Extensibility:** Isolated service architecture allows stacking independent components and protocol adapters into a single process without cross-module coupling — including the active Binary RPC, an HTTP granule gateway for Light Nodes, and an embedded Telnet admin console (used for triggering node snapshots), with clean extension points for WebSocket or custom transports.

### 2. BFT Consensus & Cryptography (`src/js/grain/node/`, `src/js/bc_tools/`)
* **Quorum-Based BFT Consensus (v2):** A round leader broadcasts a signed block proposal (`PushOfferREQ`). Validators execute the state transition deterministically and return `ValidateBlockRSP`. Aggregating **>67% voting power** forms a `ValidateBlockCERT` for instant finality.
* **Deterministic Liveness & Recovery:** If quorum cannot be reached, validators form a deterministic empty-transition proof (`AbortTargetCERT`) to advance the epoch cleanly without chain stalls.
* **Dual Hash-Linked Chains:** Every block header commits to both the resulting state root and the predecessor block's `BlockInfo` hash (`head_block_hash`), keeping chain linkage independent of certificate variants.
* **Versioned Validator Keys:** Nodes register **BLS** (for threshold signature aggregation) and **Ed25519** keys with Proof of Possession (PoP) and explicit key versioning inside certificates.

### 3. Storage & Smart Contract Execution (`src/qjsi/`, `src/js/jsi/`)
* **Granular Content-Addressed Merkle State & Light Nodes:** The entire ledger state is stored as a granular Merkle tree backed by **RocksDB**. Content-addressed granules enable automatic structural sharing, fast catch-up, and a **mobile-friendly Light Node mode** — lightweight clients (e.g., on smartphones) fetch only the required state granules on demand via synchronous HTTP requests alongside local storage.
* **Deterministic QuickJS VM:** A patched, sandboxed QuickJS engine executes smart contracts deterministically with strict gas and execution-tick metering.

---

## System Overview

```mermaid
flowchart LR
    subgraph Gateways ["Protocol Gateways (Isolated Threads)"]
        RPC["Binary RPC (TCP)"]
        HTTP["HTTP Gateway\n(Light Node Granule Sync)"]
        Telnet["Telnet Console\n(Snapshots)"]
    end

    subgraph Core ["MTJS Event Bus (Zero-Copy Intrusive Ptrs + Backroute)"]
        Bus(("Event Router"))
        Timer["Tickless Timer Service\n(timed_wait / Monotonic)"]
    end

    subgraph Node ["GRAIN Node Services"]
        Consensus["BFT Consensus Engine\n(BLS / Ed25519 Quorums)"]
        VM["Patched QuickJS VM\n(Gas & Tick Metered)"]
        Storage["Granular Merkle Tree\n& RocksDB Store"]
    end

    RPC <--> Bus
    HTTP <--> Bus
    Telnet <--> Bus
    Timer <--> Bus
    Bus <--> Consensus
    Consensus <--> VM
    Consensus <--> Storage
```

---

## Benchmarks & Current Status

### HTTP Throughput Benchmark (ARM64 Linux VM on Apple M4)
Trivial HTTP server stress test comparing the **MT (Megatron)** C++ core and **MTJS** (`src/js/ts/dist/mt/t_http.js` on QuickJS) against standard stacks in the same ARM64 Linux environment:

| Stack / Runtime | Throughput (RPS) | Notes |
| :--- | :--- | :--- |
| **Go (`fasthttp`)** | ~590,000 | Go netpoller + zero-alloc HTTP |
| **Rust (async HTTP)** | ~509,000 | Native Rust async runtime |
| **MT Core (Pure C++)** | **~500,000** | **Custom intrusive pointers, zero-copy event bus (~2.5x faster than Boost)** |
| **MTJS (`t_http.js` / QuickJS)** | **~380,000** | **Interpreted JS running atop MT C++ core (~1.9x faster than Boost C++)** |
| **C++ Boost (Asio/Beast)** | ~200,000 | Standard template-heavy C++ networking |

### Blockchain Cluster Status
* **Multi-Node Consensus:** Verified on a **10-node BFT cluster** executing deterministic state transitions, catch-up sync, and round recovery.
* **Transaction Load:** Passes the **100k-ticket stress scenario** (`pipeline.sh`), verifying state root convergence across all validators.
* **Testnet Launch:** Public testnet deployment scheduled for **January 2027**.

---

## Repository Layout

```text
├── src/
│   ├── mt/             # MT / Megatron C++ core: event loop, intrusive ptrs, tickless timers, RPC, RocksDB
│   ├── qjsi/           # Patched QuickJS engine for deterministic contract execution
│   ├── js/jsi/         # Smart contract VM bindings, gas & tick metering
│   ├── js/bc_tools/    # Granular Merkle tree, content-addressed objects, BLS/Ed25519 certificates
│   ├── js/grain/node/  # BFT consensus v2, round management, offers, sync & catch-up
│   └── js/ts/          # TypeScript smart contract SDK, test harness & regression pipeline
├── docs/               # Protocol specifications, testnet guides, and recovery architecture
├── CONSENSUS-V2.md     # Active BFT consensus protocol specification
└── AGENTS.md           # Build conventions, architecture rules, and development guidelines
```

---

## Quick Start & Testing

### 1. Build the C++ Node Binary
```bash
# Builds bin/mtjs via CMake
./build_one.sh
```

### 2. Compile TypeScript Contracts & Test Harness
```bash
cd src/js/tsi && ./r.sh
cd ../ts && ./r.sh
```

### 3. Run the 10-Node Regression & Load Pipeline
```bash
# Suites: full | storage | byz | all
~/mtjs/src/js/ts/dist/pipeline.sh --suite full
```
*(Note: The all-in-one 10-node local cluster harness uses ~7–9 GB RSS under the 100k-ticket load test; production/testnet deployments run one node process per host. See `docs/grain/testnet.md` for details.)*

---

## Documentation

* **[DOCS.md](DOCS.md)** — Complete documentation index
* **[CONSENSUS-V2.md](CONSENSUS-V2.md)** — Active BFT consensus specification (`PushOfferREQ` / `ValidateBlockCERT` / `AbortTargetCERT`)
* **[docs/grain/testnet.md](docs/grain/testnet.md)** — Multi-host testnet deployment architecture
* **[docs/grain/recovery.md](docs/grain/recovery.md)** — Round recovery and catch-up protocol after node outages
* **[docs/grain/contracts-dev.md](docs/grain/contracts-dev.md)** — Writing deterministic QuickJS smart contracts
* **[AGENTS.md](AGENTS.md)** — Architectural conventions and engineering guidelines

---

## License

This project is licensed under the **MIT License** — see the [LICENSE](LICENSE) file for details.

