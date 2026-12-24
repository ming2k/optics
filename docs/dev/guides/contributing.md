# Contribute a change

## Establish scope

Triage the issue or review. Identify the observed behavior, impact,
affected contracts and owner. Record how to reproduce the problem and
what result would demonstrate a fix. Mark assumptions and missing evidence.

Check the [decision criteria](../../governance.md#decisions). For an
architectural proposal, start with the [ADR template](../../adr/template.md)
and request review of the draft before committing to the design.
For a local change, keep the discussion in the review.

## Review and verify

1. Agree on observable acceptance criteria with the affected maintainers.
   Resolve objections through the [responsible authority](../../governance.md#authority).
2. For an architectural change, record the decision and approval in the
   [ADR and register](../standards/documentation.md#decision-records)
   before relying on the new contract.
3. Apply the [engineering standards](../standards/README.md). Change the
   implementation, checks and affected documentation together. Record
   user-visible changes and migrations in the [changelog](../../../CHANGELOG.md).
4. Run the [relevant checks](testing.md). Report failures, skipped coverage
   and unverified assumptions. Link measurements to their test or experiment.
5. Record approval of the implementation in the review or commit.

## Close the work

Move reusable findings to their [permanent home](../standards/documentation.md#placement).
Keep unresolved work in the issue or review with an owner. Remove temporary
handoffs once their evidence and remaining actions have been transferred.

For a [material incident](../../governance.md#incident-reviews), write an
[incident review](../standards/documentation.md#incident-reviews). Link it
from the incident or corrective change and follow each action through
verification.
