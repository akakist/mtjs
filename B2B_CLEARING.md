# High-Performance B2B Clearing & Electronic Trade Credit Engine

**Product direction and target operating model.**

This document describes what the platform is intended to become, not a claim that
every capability and benchmark below already exists. The C++/QuickJS/RocksDB node
runtime is the existing foundation; the B2B clearing contracts, electronic-bill
modules, hosted testnet and enterprise SLA are product workstreams.

Status labels used below:

- **Now** — present in the node runtime or the current development harness.
- **Reference / planned** — designed, specified or under active development; not yet
  a shipped production module.
- **Target** — an expected performance or scale envelope to be validated.
- **Later** — deliberately deferred to a separate workstream.

---

## 0. Current vs. target at a glance

| Capability | Status | Expected model |
| :--- | :--- | :--- |
| **C++ / QuickJS / RocksDB node runtime** | **Now** | Lean node for deterministic contract execution and state transitions |
| **Deterministic quorum-based consensus with abort/empty-block recovery** | **Now, under active hardening** | No probabilistic finality once a final certificate is formed; leader splits are resolved by abort |
| **Hierarchical granules, TTL, garbage collection** | **Now** | Native state primitives for bounded-life objects; B2B lifecycle modules use TTL/GC |
| **Ed25519, secp256k1, p256, BLS12-381** | **Now** | Standard key management and aggregated BFT signatures |
| **Permissioned pools and whitelist checks** | **Now at contract level; B2B registry module planned** | Closed B2B pools with membership and transfer restrictions |
| **B2B clearing contract suite** (`registerMember`, bill deposit, settlement, burn, default) | **Reference / planned** | Reference modules delivered with a pilot or custom engagement |
| **Electronic bill of exchange / electronic trade document module** | **Reference / planned, jurisdiction-specific** | Technical controls to support e-bill/e-trade models where the legal regime permits them |
| **Clearing units, internal DEX, credit/reputation** | **Later** | Closed-loop circulation and liquidity features after the core clearing workflow |
| **Hosted public testnet and faucet** | **Later / on request** | Development harness is available; public hosted service is a roadmap item |
| **Managed BFT cluster and SLA** | **Commercial roadmap** | Operations, monitoring, backups and support packages once the target deployment is validated |

This table is the authoritative status summary for the rest of the document.

---

## 1. Core Architectural Direction

The target architecture is a deterministic, BFT-style replicated platform built on a
custom **C++ / QuickJS / RocksDB** runtime. It is intended for **Supply Chain
Finance**, **B2B Mutual Credit Networks**, and **Electronic Trade Documents** where
the legal and regulatory structure supports them.

### Design rationale

- **EVM networks (Ethereum, Polygon):** contract state has no protocol-level TTL or
  automatic business-object GC. Closed invoices remain unless the application deletes
  them; historical state pruning is a client/implementation concern. State-heavy
  checks can also be expensive in gas.
- **High-throughput L1s (Solana, Sui):** they offer high throughput, but with
  network-specific hardware expectations, storage deposits/rent mechanics, and
  specialized Rust/Move development. Exact sizing depends on the network and role.
- **Enterprise DLTs (Corda, Fabric):** they provide strong permissioning and
  enterprise workflows, with JVM/Go stacks and significant integration and
  operations effort. Licensing and support models vary; they are not universally
  vendor-locked.

### What we are building

- **C++ Node + QuickJS Runtime:** TypeScript business logic over a native node.
- **Hierarchical Granules with TTL:** native tree-structured state
  (`pool -> member -> invoice_granule`) with bounded-lifetime objects.
- **Automatic Garbage Collection (GC):** expired or settled objects can be queued
  for pruning, keeping the working database compact over long-lived deployments.
  GC semantics for B2B obligations are part of the planned contract module.
- **Permissioned Perimeter:** closed B2B pools where membership and
  transfer/endorsement rights are enforced by the contract layer. A reusable B2B
  membership/registry module is planned.
- **No Fiat Gateway Coupling:** the protocol core is intended to be a deterministic
  clearing and obligation ledger, not a custodial fiat account. This is a technical
  boundary and not a regulatory exemption.

---

## 2. B2B Clearing & Electronic Trade Document Lifecycle

**Status: reference workflow, planned.** The function names below describe the target
B2B module and the expected lifecycle. They are not yet a shipped, generalized
contract suite in the open-source runtime.

The intended model is a two-layer clearing design aligned with the technical
requirements of **UNCITRAL MLETR**, the **UK Electronic Trade Documents Act 2023**,
and **US UCC Article 12**, where those regimes apply and have been adopted. Legal
effectiveness is jurisdiction- and agreement-specific; this document is not a
compliance certification or legal advice.

1. **Member Onboarding (`registerMember`):** a pool operator or consortium council
   registers verified corporate participants (`pool:{id}:member:{pubkey}`), sets
   credit limits and maintains a pool-internal settlement reputation.
2. **Bill Deposit and Liquidity (`depositBillAndMint`):**
   - A supplier delivers goods on deferred terms and receives an electronically
     accepted bill of exchange from the buyer.
   - The bill is represented as a non-fungible granule
     (`pool:{id}:bill:{bill_id}`) with a `TTL` matching its maturity.
   - The reference contract mints equivalent **closed-loop clearing units** to the
     supplier. The legal classification of those units must be reviewed before a
     production deployment.
3. **Closed-Loop Circulation (`transfer`):** clearing units circulate among
   whitelisted pool members for eligible goods and services, or are traded against
   liquidity providers in internal pools once that module is enabled.
4. **Maturity Settlement and Burn (`burnAndExtinguish`):**
   - The debtor acquires the required clearing units and submits them for settlement.
   - The contract burns the units, marks the bill as extinguished and queues it for
     automatic GC, and updates the pool-internal settlement reputation.
5. **Default Handling (`protestBill`):**
   - If `TTL` expires without settlement, the contract records default evidence,
     reduces the debtor's credit limit and routes the cryptographic proof to the
     pool's reserve/recovery process.
   - "Protest" here means an on-chain evidence record. It is not a substitute for a
     legal protest or other formal proceeding.

---

## 3. Expected Performance Envelope

**Status: target, to be validated.** The numbers below are design targets, not
measured production results. A benchmark report must specify hardware, topology,
contract shape, state size, transaction mix, block size and the measurement window.

Reference topology matters: the development harness is a **single-process 10-node
test harness**. A production deployment is expected to run **one node process per
host**; per-node memory, CPU and disk sizing must be measured on the target workload.

| Metric | Target | Validation note |
| :--- | :--- | :--- |
| **Throughput** | **300–500 TPS** on complex clearing contracts | Target for the reference contract mix and target cluster; block size to be set by the benchmark |
| **Contract execution** | **~2 ms** for a compact business contract | Microbenchmark target: warm state, single contract, excluding network and consensus |
| **Finality** | **Sub-5 s** in the target 10-node cluster | Measure block production and finality separately; do not present one as the other |
| **Node recovery** | **~10 s** for a small-state test scenario | Production recovery depends on state size, disk, network and the number of missed nodes |
| **Fee model** | **1 internal token = 1 gas** target | Define the token/fee price, gas schedule and transactions per user/year before publishing a dollar figure |
| **Fee / storage economics** | **~$0.005 / user / year** target | Requires an explicit model: transactions per user/year, token/fee price, storage profile, self-hosted vs managed |
| **Cryptography** | Ed25519, secp256k1, p256, BLS12-381 | Present in the runtime; cryptographic choices must be validated for each deployment |

At the target unit economics above, a 20M-user network would be approximately
**$100k/year under the stated model**. That is an illustrative target, not a quote:
it excludes managed SLA, hardware/operations, ERP integration and legal/compliance
costs.

The 300–500 TPS target and the finality target are independent goals. They must be
reconciled in the benchmark report: if a block carries a fixed number of
transactions and is produced every few seconds, the resulting steady-state TPS is
determined by that relationship.

No production SLA, fee quote or capacity guarantee is implied by this section.

---

## 4. Directional Platform Comparison

**This is a directional comparison, not a benchmark.** Alternative systems have
different deployment models and trade-offs.

| Feature | Our target design | Public EVM networks | High-throughput L1s | Enterprise DLTs |
| :--- | :--- | :--- | :--- | :--- |
| **State lifecycle** | Native TTL + GC primitives for ledger objects; B2B GC policy planned | No protocol-level TTL for contract state; app-level deletion and client pruning are separate | Storage deposits, rent/rebates and state limits vary by network | Archiving/pruning depends on the product and deployment; permissioning is a core feature |
| **Hardware model** | Target 10-node reference cluster; production one node per host | RPC and archive-node operating costs | Validator/full-node requirements vary by network and role | JVM/Go enterprise infrastructure; integration and operations effort |
| **Contract language** | TypeScript on QuickJS | Solidity | Rust / Move and network-specific tooling | Java / Kotlin / Go and product-specific chaincode/contracts |
| **Permissioning** | Contract-level whitelist and membership primitives; reusable B2B module planned | Contract storage and access checks, with gas cost | Custom token/account extensions | PKI, channels, private data and enterprise identity integrations |
| **Licensing** | Node runtime under MIT; commercial contracts and services separate | Open-source clients and networks | Open-source networks | Open-source projects with their own licenses; commercial support is common |
| **Assurance** | Open-source auditability; third-party audit can be scoped | Ecosystem audits and tooling | Ecosystem audits and tooling | Enterprise support and audits depend on the vendor/project |

---

## 5. Engagement and Commercial Roadmap

The intended model is **Open Core**: the node runtime is open source under the
**MIT License** for auditability, while custom contract development, ERP/CRM
integration and managed BFT operations are commercial services. The packages below
are **indicative** and depend on scope; they are not current SLA commitments.

- **Development sandbox:** available through the development harness. The hosted
  **public testnet and faucet are planned / available on request**, not an instant
  public service in this document.
- **Pilot Deployment (target 2–3 weeks):** dedicated test cluster, one custom
  TypeScript clearing contract and load testing on the customer's scenario
  (**indicative $3,000–$7,000**).
- **Production MVP (target 1–3 months):** ERP/CRM integration through RPC/HTTP,
  three to five custom contracts, security review and gas/fee-cost review
  (**indicative $10,000–$25,000**).
- **Managed Cluster and Support (target, monthly):**
  - *Basic (8/5):* security patches and engineering support — **indicative
    $1,500–$3,000 / month**.
  - *Business (24/7):* monitoring of the target 10-node BFT cluster, RocksDB
    backups, failover runbooks and minor contract updates — **indicative
    $4,000–$8,000 / month**.
  - *Enterprise / Consortium:* dedicated protocol engineer, custom ERP connectors
    and governance/upgrade support — **indicative $10,000–$20,000+ / month**.

### Next milestones

1. Harden the consensus/cache implementation and publish a reproducible benchmark
   report.
2. Deliver the reference B2B clearing contract suite and electronic-trade-document
   module.
3. Validate the legal and regulatory wrapper in each target jurisdiction.
4. Stand up the hosted public testnet and faucet.
5. Run a production pilot and define the measurable SLA.

---

## 6. Legal and Regulatory Boundaries

**This is not legal advice.** B2B clearing, payment services, electronic money,
token issuance and electronic trade documents are regulated differently by
jurisdiction.

- B2B clearing may be a licensed or otherwise regulated financial activity. A
  production deployment should use an appropriately licensed partner or a
  jurisdiction-specific contractual structure, with local counsel.
- The legal validity of electronic trade documents depends on the applicable
  regime. The UK Electronic Trade Documents Act 2023, the UNCITRAL MLETR model law
  and US UCC Article 12 are relevant where implemented; adoption is not global.
  In Russia, for example, a bill of exchange must be on paper under Federal Law
  No. 48-FZ, and the MLETR regime has not been adopted.
- Clearing units may be characterized as electronic money, a security, a digital
  financial asset or an internal accounting unit depending on their design.
  "No fiat gateway" does not by itself remove AML, payment, tax or regulatory
  obligations.
- `protestBill` records evidence. It is not a legal protest or a court judgment.
  A pool-internal "credit reputation" is not the same thing as a regulated credit
  score.
- Software compliance cannot be claimed in the abstract. The legal analysis
  attaches to the jurisdiction, the participants, the contract terms and the
  specific instrument.

---

## 7. What We Are Building Toward

We are building a **lean, deterministic, permissioned B2B clearing engine** with:

- a native C++/QuickJS/RocksDB runtime;
- bounded-lifetime state and GC primitives;
- a reference B2B clearing and electronic-trade-document module;
- a validation path for regulated production deployment;
- transparent benchmarks and an honest separation between what exists now and what
  is planned.

The target is not "another public blockchain". The target is a compact,
auditable settlement layer for closed B2B networks and trade-finance workflows,
within a legal and operational structure that can be defended.
