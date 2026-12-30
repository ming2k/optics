---
id: ADR-0235
title: "Separate Optics graphics infrastructure from the Portico application framework"
status: accepted
date: 2026-12-30
scope: [gfx, text, window, ui, app, build-system, rust, docs]
amends: [ADR-0160, ADR-0164, ADR-0166, ADR-0169, ADR-0170, ADR-0174, ADR-0177]
superseded_by: null
negative_knowledge: true
---

# 0235. Separate Optics and Portico

- Status: Accepted
- Date: 2026-12-30
- Decider: Project maintainer
- Decision record: On 2026-12-30 the maintainer directed implementation of the graphics and application framework split, including Rust bindings, and explicitly selected sibling project roots over a nested Portico directory.

## Context and problem statement

A game engine uses indexed geometry and Canvas under its own host. Desktop
and mobile applications also need a window loop, interactive widgets and
platform services. The graphics distribution used to build a desktop host
even with text disabled. An Android application had to reproduce native
startup and directory discovery independently of its rendering needs.

## Decision

Optics provides graphics infrastructure for interactive software.
[Graphics](../../libs/gfx/meson.build) owns graphics API objects, rendering,
synchronization, WSI, swapchains and presentation. [Text](../../libs/text/meson.build)
owns shaping, layout, font discovery and glyph caches. The scope of 2D
applies to Canvas. The [indexed pass](0232-portable-indexed-pass.md)
remains available to applications that own scene and material semantics.

Portico is a separate repository and build. It owns the native OS objects,
input, display pacing, UI and application shell. A host lends native handles
through the public gfx surface descriptor. It retires rendering before
releasing those handles. The dependency directions of
[ADR-0166](0166-one-way-library-graph-and-enforced-invariants.md) remain.
Only the Portico application shell binds its window and UI libraries.

- Narrow the [umbrella](0160-unified-optics-c-facade-and-umbrella-distribution.md)
  and [feature flags](0164-umbrella-feature-detection-flags.md) to gfx and
  optional text. WASI remains gfx-only.
- Apply the [Cargo layout](0169-root-crates-layout-optics-namespace-and-shared-build.md)
  and [namespace](0170-semantic-module-naming-and-optics-namespace.md) within
  each project. Move window, UI and app to Portico across headers, symbols,
  packages and crates. Remove their former names without forwarding aliases.
- Amend the library inventory and overall 2D designation in
  [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md)
  and [ADR-0177](0177-absorb-motion-into-ui.md). Core purity still applies.
  Header-only motion follows UI. Historical references to these components
  describe the source tree at the time of the decision.

## Alternatives and evidence

A separate Wayland service would split ownership of one event loop between
two libraries. A nested framework would keep application code in the graphics
distribution. Neither helps a graphics-only client. A generic storage API
would duplicate filesystem and database operations when the platform
difference is the application directory. Keep storage policy in consumers.

## Consequences

Optics must build and test without a Portico checkout or a display server.
The install plan, symbol inventory, workspace checks and external C/C++
consumers check the smaller surface. Portico checks the inverse integration
against the public SDK, including mixed C and Rust clients. A change spanning
both distributions requires testing paired revisions. A successful cross
build is insufficient evidence for a device support claim.

## References

- [Governance](../governance.md#decisions)
- [Architecture](../dev/standards/architecture.md)
