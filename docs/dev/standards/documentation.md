# Documentation standard

## Placement

Apply the [documentation policy](../../governance.md#documentation) by
choosing the audience first, then the reader's purpose. Name the page
for its subject. Split material when it serves a separate purpose or
changes on a different schedule.

Use Diátaxis for [user documentation](../../index.md#using-optics).
Provide stable entry points for tutorials, how-to guides, reference and
explanation. These sections may link to ADRs and must not link into
`docs/dev/`. Contributors may reference public documentation.

Organize [engineering documentation](../index.md) by what the reader
needs and what change would make the answer inaccurate.

| Under `docs/dev/` | Purpose | Update when |
| :--- | :--- | :--- |
| `standards/` | Define requirements, scope and enforcement | A constraint or its verification changes |
| `guides/` | Complete a task and confirm the result | Prerequisites, steps or expected results change |
| `internals/` | Explain mechanisms, trade-offs and limits | Implementation or evidence changes |
| `postmortems/` | Preserve incident findings and prevention | New evidence or verified remediation becomes available |

Keep cross-cutting overviews directly under `docs/dev/` when no single
category fits. Requirements and procedures belong in their respective
categories regardless of scope. Create a directory with its first
document. Reserve the repository root for build entry points and
project-wide documents.

## Navigation

Link the [charter](../../governance.md) from the repository README.
Keep the charter's routes to the public, engineering
and decision entry points intact. Each entry point directs readers to
its own material. The [link check](../../../tests/project/test_doc_links.py)
verifies these paths independently of link labels and order.

Use an `index.md` or `README.md` where it provides a stable entry point,
reading order or choice of paths. Merge duplicate navigation. Contributor
directories need no index by default. Link new material from the relevant
topic or task. Change an entry point only when reader choices change.
Generate exhaustive inventories from their source when needed.

## Markdown

Use one page title, consecutive heading levels, labeled code fences and
tables with headers. Keep examples consistent with the engineering
standards. Use descriptive relative links, explicit `.md` extensions and
GitHub heading anchors. Repair incoming links when moving material.

The offline check covers links, reference definitions and images in
the root `README.md` and `CHANGELOG.md` and in Markdown under `docs/`,
`examples/` and `tools/`. Use hash-prefixed headings for fragment targets.
Check external URLs and embedded HTML during review.

## Decision records

Use the [ADR template](../../adr/template.md) and the
[decision process](../../governance.md#decisions). Name the file
`NNNN-short-title.md`. Keep each frontmatter field on one line. Use a
double-quoted title and a list of ADR identifiers for `amends`. Record
only direct partial changes there. Use `superseded_by` for a full
replacement. Link the affected clauses in the decision.

The frontmatter determines the current status. Keep the visible status
in sync. Start at `draft`, then record `accepted` or `rejected`. On full
replacement, mark the earlier record `superseded` and link the direct
successor in its status line. Preserve each identifier, path and original
date. Repair links and metadata without rewriting settled decisions.

Starting with [ADR-0216](../../adr/0216-project-governance-and-engineering-standards.md),
every decided record must include a `Decider` and a dated `Decision record`
or review link. Leave these pending on drafts. Retain the original
attribution of older decisions.

Maintain the introduction to the [register](../../adr/index.md) by hand.
Regenerate the table from the records and check the result from the
repository root.

```sh
python3 tools/check_adrs.py --write
python3 tools/check_adrs.py
python3 -B tests/project/test_doc_links.py
```

Both checks run in the Meson `lint` suite. Reviewers verify the decision
and approval evidence.

## Incident reviews

Use `docs/dev/postmortems/YYYY-MM-DD-<slug>.md` for an
[incident review](../../governance.md#incident-reviews). Record the
date, severity, affected components, authors, impact and resolution.
Reconstruct the UTC timeline from evidence. Mark unknowns and separate
hypotheses from facts. Explain the trigger, contributing conditions and
missed defenses without assigning personal blame.

For each preventive action, record an owner, a mechanical safeguard and
how to verify it. Append corrections and verified outcomes while
preserving the original timeline.
