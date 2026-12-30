---
id: ADR-0216
title: "Separate project governance from engineering standards"
status: accepted
date: 2026-12-25
scope: [docs, governance, dev]
amends: [ADR-0125, ADR-0126, ADR-0183]
superseded_by: null
negative_knowledge: true
---

# 0216. Separate project governance from engineering standards

- Status: Accepted
- Date: 2026-12-25
- Decider: Project maintainer
- Decision record: On 2026-12-25 the maintainer explicitly approved this
  proposal during the governance review and authorized recording that
  approval in ADR-0216.

## Context and problem statement

Decision authority, review and knowledge retention apply across the
project. Interleaving them with language and backend contracts made
ownership unclear. Separate proposal and decision documents repeated
deliberation. The ADR index and visible status lines could disagree with
the records they summarized.

## Decision

Give project policy a stable [governance entry point](../governance.md)
and each rule one authoritative home. Project maintainers retain final
authority and can delegate a defined scope. Review a proposal in its draft
ADR and record the decision, decider and approval there. Keep technical
constraints in [engineering standards](../dev/standards/README.md).

Organize contributor material by responsibility and lifetime. Keep
cross-cutting overviews at the contributor root. Preserve the four
public Diátaxis entry points and their boundary with contributor docs.
Split policies when ownership, review or retrieval needs diverge.

### Amendments

- Amend [ADR-0125](0125-docgov-decoupling-standards-consolidation-and-documentation-modernization.md)
  §1 to move project policy and decision procedure out of engineering
  standards. Withdraw §2. Project navigation starts at the repository
  README and continues through the charter. Retain local verification
  under §4 and replace the retired commands.
- Amend [ADR-0126](0126-developer-tooling-domain-modularization-and-unified-optics-cli.md)
  §§1–2 and 4 for documentation checks. Run standalone Python checks in
  the [Meson suites](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/tests/optics/meson.build) used by CI.
- Amend [ADR-0183](0183-retired-capability-claims.md) §1 to permit
  corrections to lifecycle metadata, displayed status and navigation.
  Preserve historical decisions and reasoning. Generate the register
  from records.

## Alternatives and evidence

- Putting all standards in governance couples policy to platform changes.
- Duplicating the public hierarchy inside the contributor tree divides
  related engineering work without clarifying who owns it.
- Splitting each policy into a separate file adds navigation before an
  independent maintenance need arises. File count and layout remain
  editorial choices.
- A separate RFC register needs a second identifier and a handoff into
  the decision history. A draft ADR already supports review and rejection.

## Consequences

Contributors record amendments and direct successors at the source.
The [ADR check](../../tools/check_adrs.py) verifies lifecycle consistency
and index freshness. The [link check](../../tests/project/test_doc_links.py)
verifies local Markdown destinations and public audience boundaries.
Reviewers verify authority, evidence and the meaning of affected clauses.
