---
id: ADR-0183
title: "Retired capability claims — superseded ADRs, a purity gate with teeth, and no stale example inventory"
status: accepted
date: 2026-11-29
scope: [docs, tools, gfx, ui]
amends: [ADR-0174, ADR-0171, ADR-0182]
superseded_by: null
negative_knowledge: true
---

# ADR-0183: Retired capability claims

- Status: Accepted
- Date: 2026-11-29
- Deciders: Optics Architecture Working Group
- Consulted: gfx core, ui render, tooling, docs
- Informed: Core Engineering
- Amends: [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md), [ADR-0171](0171-curated-examples-taxonomy-and-showcase-design-system.md), [ADR-0182](0182-published-bindless-contract-and-custom-effect-seam.md)

## Context

[ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md)
retired `libs/material`, the branded OS surface shaders, `libs/svg`,
`libs/scene`, the 3D scene core, and the bundled icon pack. It named ADR-0063 as
superseded by listing it in its `Supersedes:` line, and the deletion itself
landed in one 40 131-line commit.

Two artefacts of that retirement are still wrong, and both actively mislead a
reader rather than merely being untidy. A third is a smaller instance of the same
failure: prose inventories that ADR-0174 invalidated while leaving the decisions
they describe intact.

### 1. Twenty-one ADRs that ADR-0174 in fact replaced still said "Accepted"

`docs/adr/index.md:3-5` states the rule:

> ADRs are numbered, append-only, and immutable once Accepted. To revise a
> decision, write a new ADR and update the old one's status to
> "Superseded by ADR-NNNN".

`docs/dev/standards/adr.md:47-54` repeats it as a lifecycle contract. Yet after
ADR-0174 these files still carried `status: accepted` and `superseded_by: null`:

**Surface materials and the material library** — 0046 (liquid glass as a
convex-lens material), 0048 (textured surface materials), 0050 (single-body
liquid-glass focus field), 0063 (liquid glass moves to prism), 0065 (per-group
overrides and backdrop stats), 0079 (layered backdrop material), 0080 (explicit
offscreen composition graph — a Rust crate that no longer exists), 0096 (mica
foundation material), 0100 (liquid-glass dual-rim TIR), 0101 (physical sampling
governor for material dispatch), 0102 (dielectric optics and contact AO), 0134
(material/scene attribution), 0137 (backdrop-layer revision caching), 0139
(footprint-sized material slabs), 0140 (prism slab convergence), 0141 (material
pipeline pre-warming), 0142 (prism-rs descriptor modernization).

**Retired format parsers and icon paint runs** — 0076 (per-shape paint runs for
runtime SVG icons), 0111 (lens runtime SVG mixed paint runs), 0150 (SVG as a
document compiler), 0161 (reticle vector compiler and vista boundary).

`docs/adr/index.md` published all of them as "Accepted". A reader who starts from
0046 or 0100 — both of which describe a shipped capability — concludes that
liquid glass is a current Optics feature, then fails to find `libs/material`. The
repository generated the question "should we add liquid glass?" from its own
reference documents.

### 2. The purity gate cannot detect most of what it forbids

`tools/check_library_purity.py` is the mechanical enforcement of the ADR-0174
red line. Its `MATERIAL_RE` was:

```python
r"\boptics_material_[A-Za-z0-9_]*"
r"|\bprism_[A-Za-z0-9_]*"
r"|\bliquid_glass\b"
r"|\bfrosted_glass\b"
r"|\bacrylic_[A-Za-z0-9_]*"
r"|\bmica_[A-Za-z0-9_]*"
r"|#\s*include\s*<optics/material(?:\.h|/)"
```

and it scanned `libs/gfx` and `libs/ui` with `glob("**/*.[ch]")`.

Three defects, each measured rather than assumed:

- **`\b` anchoring defeats identifier fragments.** `\bliquid_glass\b` matches the
  bare word only. It does **not** match `optics_gfx_effect_liquid_glass`,
  `liquid_glass_apply`, or `OPTICS_GFX_EFFECT_LIQUID_GLASS`, because `_` is a word
  character. Ten of the twenty-two spellings in the gate's own self-test were
  missed by the old pattern, including every real shape a reintroduction would
  take.
- **`.slang` was never scanned.** The glob covered 73 `.c`/`.h` files in
  `libs/gfx` and zero of its 20 `.slang` files. A surface material's algorithm
  lives in its compute shader; copying `liquid_glass.comp.slang` back into
  `libs/gfx/src/effect/shaders/` left the gate green. This was verified by
  running the old gate against exactly that arrangement.
- **Enum and macro spellings were invisible.** `MATERIAL_RE` had only lowercase
  forms and the `prism_` prefix. `OPTICS_UI_MATERIAL_MICA` and
  `OPTICS_GFX_EFFECT_LIQUID_GLASS` — precisely the C-ABI leak ADR-0174:28
  identified — passed.

The consequence is worse than having no gate. `docs/dev/testing.md:161` and
`docs/dev/standards/architecture.md:62` both cite `library_purity` as the
enforcement of the boundary, so a reviewer reads a green run as evidence. That is
the "toothless declaration" `docs/dev/standards/adr.md` names as an anti-pattern.

## Decision

### 1. Update the superseded ADRs in place

Each of the twenty-one ADRs above gets `status: superseded` and
`superseded_by: ADR-0174`, and `docs/adr/index.md` is regenerated to match. The
file bodies are not rewritten: the lifecycle is a frontmatter transition, and the
historical reasoning stays intact as negative knowledge.

ADR-0174's own `Supersedes:` line is extended to list all of them, so the
relationship is stated from the decision that caused it rather than only from the
records it retired.

### 2. The purity gate matches families, and proves it

`MATERIAL_RE` becomes case-insensitive and matches identifier fragments and enum
families:

- `optics_material`, `prism_`;
- `liquid_glass`, `frosted_glass`, `frosted_vibrancy`, `acrylic`, `mica` as
  substrings, plus explicit `\bmica\b` / `mica_` / `_mica` for the word-boundary
  case;
- `OPTICS_(UI|GFX)_…(LIQUID_GLASS|FROSTED|ACRYLIC|MICA)…` for the C-ABI forms;
- the removed `<optics/material.h>` include.

Validation is a data table, not reasoning in a comment:

- `MUST_MATCH` — 22 spellings the gate must reject, covering the retired prefix,
  the shader/file names, identifier fragments, the enum forms, and the removed
  header.
- `MUST_NOT_MATCH` — identifiers that must keep working, so the rule stays a
  boundary and not a keyword ban (`optics_gfx_effect_blur`,
  `optics_gfx_bindless_register_storage_buffer`, and unrelated words that contain
  the same letters).
- Two prose cases: a comment *naming* a retired material and a string literal
  naming one must not fail, because the rule must remain describable.
- An assertion that `.slang` is in `BOUNDARY_SUFFIXES`.

`--self-test` runs the table; the `lint` suite registers it as
`library_purity_selftest` next to the tree scan. A pattern that stops catching
what it claims now fails CI on its own.

### 3. Shader sources are in scope

`BOUNDARY_SUFFIXES` is `{.c, .h, .slang, .glsl, .comp, .frag, .vert}` and
`library_sources()` walks that set. A surface look is a compute shader; a gate
that reads only `.c`/`.h` cannot see the thing it forbids.

### 4. Prose that states a retired inventory or option set is corrected

Decision records are not the only place a retired capability survived in prose.
Four documents published state that a later ADR had already replaced:

| Document | Stale claim | Replaced by |
|---|---|---|
| ADR-0171 | listed `headless_svg`, `material_gallery`, `scene_studio` as current; counted "8 high-signal binaries (5 starters + 3 flagship showcases)"; named `tools/check_naming.py` as its enforcement | ADR-0174 (removals), 0.0.86 (tool retirement), ADR-0182 (`custom_effect`) |
| `examples/showcase/README.md` | "Flagship desktop application" (singular, as if the taxonomy were one binary) | ADR-0174 |
| `docs/tutorials/01-getting-started.md` | told the reader to confirm the UI stack via "`text` and `svg` are both `true`" | ADR-0174 removed `-Dsvg` |
| `docs/dev/setup.md` | listed a `motion` feature option and a `-Dtext=false -Dmotion=false` build | ADR-0177 removed both |

The rule applied here is the one ADR-0171 already implies and this ADR makes
explicit: **a taxonomy or an option is binding, an inventory is a snapshot.**
ADR-0171's *decision* — exactly two top-level directories, starters versus
showcases, and what distinguishes them — is unchanged. Its *inventory* is
annotated in place (each removed entry marked with the ADR that removed it), the
count is annotated with its baseline date and the delta, and the enforcement
paragraph records that the named tool no longer exists. Bodies are otherwise
untouched, because the snapshot is history.

The live inventory and the live option set each have exactly one home — the
`meson.build` files and `meson_options.txt` — with the quick start, the tutorial
and [Run and Explore Examples](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/how-to/run-and-explore-examples.md) pointing at
them rather than restating them in a second list that can drift.

## Consequences

### Positive

- The reference documents stop asserting a retired capability is current. The
  question "is liquid glass ours?" now resolves from the index rather than from a
  repository-wide bug hunt.
- `library_purity` becomes evidence. Ten spellings that were invisible are now
  caught, the gate reads the file type that carries the algorithm, and the
  self-test fails if that stops being true.
- The self-test doubles as documentation: `MUST_MATCH` is the enumerated list of
  what "branded material" means mechanically.
- The taxonomy/inventory split gives a reusable rule: an ADR may be annotated
  when a later decision changes its facts, and must not be rewritten when it only
  changes its snapshot. A reader of ADR-0171 now sees both what it decided and
  what has since moved.

### Negative & Trade-offs

- **ADR frontmatter churn on eleven files.** One line each, plus the index rows.
  The alternative — leaving them "Accepted" — is a documented lie.
- **A fragment-matching regex is broader than a word list.** `mica` as a
  substring would match "Formica"; the pattern therefore keeps a
  word-boundary form for the bare word and prefixes for the identifier forms,
  and `MUST_NOT_MATCH` pins the acceptable cases. Over-match is a real risk of
  this approach and is tested rather than asserted away.
- `library_purity` scans 20 more files per run (the `.slang` set). Immaterial.
- The gate still cannot see a *renamed* look (say, `optics_gfx_effect_gloss`) —
  no regex can. That is deliberate: the boundary is names, and a new name is a
  new decision that needs its own ADR. The gate's job is to make the *old* names
  impossible to reintroduce silently, which it now does.

## Rejected Alternatives & Negative Knowledge

### 1. Rewrite ADR-0171's inventory to the current list

- **Why considered**: one current list is easier to read than a snapshot plus
  annotations.
- **Why rejected**: it would make the ADR describe an inventory it never decided.
  ADR-0171's count ("8 high-signal binaries") was the stated benefit of that
  decision at that date; overwriting it destroys the record of what the decision
  actually bought. Annotating keeps both facts and points the reader at the live
  list, which now has exactly one home.

### 2. Leave prose inventories alone and rely on the index

- **Why considered**: the inventory lives in `meson.build`; documentation drift is
  cosmetic.
- **Why rejected**: `README.md` and `docs/tutorials/` are the first thing a
  newcomer runs. A quick start that names a binary ADR-0174 deleted, or tells the
  reader to enable a `-Dsvg` option that no longer exists, is a broken first five
  minutes — the same class of failure as the "Accepted" material ADRs, at a
  smaller blast radius.

### 3. Delete the retired ADRs

- **Why considered**: they describe code that no longer exists.
- **Why rejected**: `docs/dev/standards/adr.md` and `index.md:3` both forbid it —
  ADRs are append-only and immutable once accepted, and in-place lifecycle
  transitions exist precisely so a superseded decision stays readable. The
  `negative_knowledge` flag exists for these files: the reasoning in 0100 about
  TIR and screen-space radiance gathering is still correct *about the look*, and
  a caller building that look out-of-tree gains from it.

### 4. Add a `retired: true` flag instead of `superseded_by`

- **Why considered**: these were retired by deletion, not replaced by a different
  mechanism.
- **Why rejected**: `adr.md` defines exactly four statuses. A fifth state with no
  defined meaning in the index, the lifecycle diagram, or any tooling is worse
  than reusing `superseded` with an explicit `superseded_by: ADR-0174`; the
  decision that retired them *is* the record that replaces them.

### 5. Keep word-boundary matching and extend the word list

- **Why considered**: fewer false positives on prose and on unrelated identifiers.
- **Why rejected**: it is what produced the defect. Any list of whole words
  misses the prefixed and suffixed spellings that are the only ones a real
  reintroduction would use; `optics_gfx_effect_liquid_glass` is not a hypothetical
  shape, it is the natural next name. Precision was recovered instead through
  `MUST_NOT_MATCH`, which is a test rather than an argument.

### 6. Move the boundary check into the C compiler with a poison pragma

- **Why considered**: a compile error is stronger than a lint failure.
- **Why rejected**: it cannot see shaders, it cannot see a rename chosen at
  runtime in a string, and it would land a build-system magic header in a stack
  whose C23 baseline is meant to be ordinary C. The lint gate plus a self-test is
  the right tool at the right layer; making it provably effective is the fix, not
  relocating it.

## Links

- Amends: [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md), [ADR-0171](0171-curated-examples-taxonomy-and-showcase-design-system.md)
- Related Standards: [ADR Standards](../governance.md#decisions), [Architecture](../dev/standards/architecture.md), [Testing](../dev/guides/testing.md)
- Gate: `tools/check_library_purity.py`, `tests/optics/meson.build`
- ADR Index: [ADR Index](index.md)
