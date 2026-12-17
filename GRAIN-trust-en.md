# GRAIN — why a business needs this (notes on trust)

This document is about **the business problem the chain solves**, not about how it
works (see `CONSENSUS-V2.md` for the protocol). It collects thoughts on trust, the
cost of trust, and why this is better than an ordinary database.

## 0. The short thesis

The chain does not sell "a database you cannot delete". It sells **a history of
obligations that cannot be rewritten without others knowing**. The verifier does
not have to believe the issuer — they verify it themselves (the state root plus
the chain of certificates).

## 1. What an ordinary database does not answer

The issuer keeps the obligations on their own server: they can edit them, delete
them, rewrite history, and the victim cannot prove it. "Trusting the issuer's
server" is trust in a person, not in a mechanism: they can lie at any moment and
nothing technical stops them.

## 2. What the chain adds

- **history is fixed by a quorum**: rewriting it means collecting >2/3 of the
  validator signatures, not pressing a button;
- **verification is independent of the issuer**: the state root (`prev_root`) and
  the certificate chain (`cert_n -> cert_{n-1}`, via `hb.head_cert_hash`);
- **anyone can run a copy** and verify it themselves — no single server has to be
  trusted;
- **cheap to verify, expensive to forge** — that is the economic point.

## 3. What an honest business gets

Trust does not appear as a line in the accounts — it converts:

- a higher willingness to pay (the buyer pays for "they cannot substitute it");
- the "what if I am cheated" friction is removed — higher conversion and
  retention;
- fewer disputes and refunds: the customer has a proof, not a promise;
- cheaper onboarding of partners and regulators (everyone sees the same state);
- lower losses from counterfeiting and resale.

In short: **either more revenue at the same volume, or the same volume at a
lower cost.**

## 4. The market and the fraudsters

Fraudsters are an externality for the honest: they devalue the word "honest",
and the honest business pays for proofs (audit, reputation, brand, insurance).
The chain removes that:

- a forged history fails verification, a genuine one passes;
- "my history is in the chain" becomes a cheap and hard-to-imitate difference;
- everyone verifies the same way — venue, insurer, regulator, customer;
- the honest business stops paying for the distrust created by others.

This is a benefit a **fraudulent competitor cannot copy**: it does not help them.

## 5. Why it is not "just a database plus a signature"

An issuer's signature proves authorship, not immutability: the issuer can sign a
new version. What is needed is a witness **independent of the issuer** that the
history did not change — that is what the quorum of certificates provides.

## 6. What the chain does not solve

- it does not prevent fraud **in the operation itself** (a fake good sold, a
  service not rendered) — it only makes it visible and provable;
- it does not replace jurisdiction and enforcement;
- it does not make trust free: validators and their incentives (stake, slashing)
  are required;
- a cloned network with the same genesis is told apart by the **anchor** (a
  trusted key in the config) — that is weak subjectivity, and it must be stated
  honestly.

## 7. Case example: tickets

- the issue cannot be "increased" retroactively, sold tickets "cancelled";
- the secondary market is visible as it is, with royalties and resale rules set
  by the issuer;
- several venues / resellers / regulators see one state;
- the buyer verifies the ticket themselves, without trusting the venue.

When a blockchain is **not** needed here: a single organiser whom everyone trusts
— a cheap signed database does the same. The value appears when there are several
participants who do not trust each other.
