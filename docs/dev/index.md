# Developer Documentation

These pages cover the internal engineering, testing, maintenance, and quality standards for the Optics monorepo:

- **[Engineering Standards](standards/README.md)** — Repository architecture topology, system invariants, C23 API guidelines, and PR review gates.
- **[Setup](setup.md)** — Install dependencies, configure the build matrix, and manage toolchains.
- **[Local Development](local-dev.md)** — Rebuild the C tree, run through Cargo, attach a debugger, iterate on shaders and UI, and run the fast test layer.
- **[Testing](testing.md)** — Run, select, debug, and extend the C, Rust, and benchmark test suites.
- **[Cross-Platform Invariants](cross-platform.md)** — Linux (Wayland), Windows (Win32), and macOS (Cocoa/MoltenVK) requirements and verification tooling.
- **[Project Layout](project-layout.md)** — Structural map of libraries, tests, examples, bindings, and documentation assets.
- **[Release & Versioning](release.md)** — Release checklist, version lockstep, and packaging procedures.
- **[Animation, Opacity & Layer Performance](animation-and-layer-performance.md)** — Premultiplied command opacity invariants, scissor-bounded layer passes, stencil synchronization, and GPU glyph batching ([ADR-0109](../adr/0109-premultiplied-command-opacity-scissor-bounded-layers-and-glyph-run-batching.md)).
- **[AI Handoff — RenderPlan Migration](ai-handoff-render-plan.md)** — Current checkpoint, next atomic cut (1B-3A), invariants, verification, and traps for the next agent.
- **[Architecture Implementation Review](architecture-review-2026-09-14.md)** — Architectural inspection, work packages, and verification evidence for ADR-0089–0094.

User-facing rendering tasks belong in the [Tutorials](../tutorials/index.md) and [How-To Guides](../how-to/index.md).
