# Project governance

## Purpose and scope

This charter binds everyone who makes, reviews or implements decisions
for Optics. It defines who may decide, what must be recorded and where
each rule belongs. The project maintainer adopted it in
[ADR-0216](adr/0216-project-governance-and-engineering-standards.md).

## Authority

Project maintainers have final authority. Trace the current mandate from
the maintainer at adoption through subsequent appointments and handovers.
Serving maintainers record appointments, departures, delegations and
revocations in a decision, review or commit accessible to contributors.
Identify who granted or changed the authority, who holds it, its scope
and its effective date. A handover requires the successor's acceptance
and transfer of outstanding obligations.

Maintainers may narrow or revoke a delegation. Delegates decide only
within their recorded scope. Refer disputes and matters that span or
fall outside those scopes to project maintainers. The existing rule
stands while authority or a dispute remains unresolved. A change of
authority leaves previous decisions in force.

## Principles

- **Single source of truth.** Maintain each rule at one authoritative source.
- **Separation of concerns.** Keep policy, decisions, implementation and
  evidence distinct.
- **Explicit authority.** Require affirmative approval within a recorded
  mandate. Merge access, silence and passing checks confer no authority.
- **Traceability.** Preserve who decided, when, why and what changed.
- **Verifiability.** State how to check each claim and where the evidence ends.
- **Proportionality.** Match review and verification to impact and the cost
  of reversal.

### Evidence and invariants

Acceptance establishes intent. Verify current behavior against the build,
implementation and reproducible checks. Investigate any discrepancy.
Record durable cross-component invariants in an ADR and enforce them
mechanically. Keep local contracts close to their implementation.

## Decisions

Seek review from affected maintainers. Record the outcome, responsible
decider, date and rationale in the review, commit or decision record.
Use an architecture decision record (ADR) when a contract requires one
or at least two conditions hold.

- Reversal would require substantial rework or a breaking migration.
- The choice affects multiple components or a shared contract.
- It places a lasting constraint on future changes.

Review a proposal in one draft ADR. Resolve material objections and
record the alternatives and evidence before accepting or rejecting it.
Only accepted decisions bind their stated scope. Amend specific clauses
or replace a decision through a later ADR. Preserve the earlier record
and its reasoning.

The authority responsible for a rule may approve a limited exception.
Record its scope, reason, owner and expiry or removal condition.
An exception that conflicts with an accepted ADR requires an amendment
or replacement first.

## Responsibilities

| Question | Start here |
| :--- | :--- |
| Who may decide or resolve a conflict? | [Authority](#authority) |
| Which architectural choices apply and why? | [Decision records](adr/index.md) |
| How do I contribute, review a change or investigate a regression? | [Engineering documentation](dev/index.md) |
| Which constraints govern an implementation? | [Engineering standards](dev/standards/README.md) |
| How do I use the libraries? | [User documentation](index.md#using-optics) |
| How can I change these rules? | [Amendments](#amendments) |

Each area maintains its own rules, evidence and navigation within its
mandate. Direct readers to the next responsible source. Keep detailed
procedures and inventories there. Add topics within an existing mandate
without amending this charter. Project maintainers assign responsibility
when no area fits.

### Documentation

Organize public material by the user's goal and contributor material by
responsibility and lifetime. Keep public instructions independent of
contributor documents. Preserve reusable findings at their source and
keep unfinished work visible.

### Incident reviews

When an incident's impact, recurrence or detection gap warrants a lasting
review, the responsible area documents causes without blame and assigns
preventive actions with verifiable outcomes.

## Amendments

Only project maintainers may change this charter's obligations or
authority rules. Apply the procedure in force before the change.
A proposal cannot authorize its own adoption. Editorial corrections
follow ordinary review.

Change the authoritative source and update affected checks, guidance
and links together. Standards must respect accepted decisions. Approved
rules take effect on reaching the default branch unless the decision
specifies a later date.
