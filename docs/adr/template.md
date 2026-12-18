---
id: ADR-NNNN
title: "<Concise, Descriptive Architectural Decision Title>"
status: draft
date: YYYY-MM-DD
scope: [gfx, ui, window, text, app]
amends: []
superseded_by: null
negative_knowledge: false
---

# ADR-NNNN: <title>

- Status: Draft | Accepted | Superseded by ADR-NNNN | Rejected
- Date: YYYY-MM-DD

## Context and Problem Statement

What is the issue we are facing? What are the forces at play —
technical constraints, project goals, prior decisions, external
requirements? State the problem, not the solution.

## Architectural Decisions

What is the change we are making — the concrete, written-down choice
that the team will follow from this point forward. One short paragraph
or a short numbered list. Reference the files that implement the
decision (`libs/<library>/src/...`).

## Rejected Alternatives & Negative Knowledge

Each alternative that was seriously evaluated, with the reason it was
rejected. This is what makes an ADR worth writing: the next reader
does not have to re-derive the trade-off.

- **Alternative A.** Why considered and why rejected.
- **Alternative B.** Why considered and why rejected.

## Consequences

What follows from the decision — positive and negative. New
invariants the code must now obey, follow-up work required, ABI or
build-system impact, documentation that must be updated.

## References

- Related Standards: [Architecture](../dev/standards/architecture.md), [Invariants](../dev/standards/invariants.md)
- ADR Index: [ADR Index](index.md)
