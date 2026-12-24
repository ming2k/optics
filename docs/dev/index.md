# Developer Documentation

These pages cover the internal engineering, testing, maintenance, and quality standards for the Optics monorepo:

- **[Engineering Standards](standards/README.md)** — Repository architecture topology, system invariants, C23 API guidelines, and PR review gates.
- **[Setup](setup.md)** — Install dependencies, configure the build matrix, and manage toolchains.
- **[Local Development](local-dev.md)** — Rebuild the C tree, run through Cargo, attach a debugger, iterate on shaders and UI, and run the fast test layer.
- **[Testing](testing.md)** — Run, select, debug, and extend the C, Rust, and benchmark test suites.
- **[WASI Canvas performance handoff](wasi-canvas-performance.md)** — Relay measurements, CPU readback, WebGPU submission costs, and checks for the next optimization pass.
- **[Cross-Platform Invariants](cross-platform.md)** — Linux (Wayland), Windows (Win32), and macOS (Cocoa) requirements and verification tooling.
- **[Project Layout](project-layout.md)** — Structural map of libraries, tests, examples, bindings, and documentation assets.
- **[Release & Versioning](release.md)** — Release checklist, version lockstep, and packaging procedures.
- **[Animation, Opacity & Layer Performance](animation-and-layer-performance.md)** — Command-level opacity, straight sRGB color contract, bounded layer passes, and GPU glyph batching ([ADR-0109](../adr/0109-premultiplied-command-opacity-scissor-bounded-layers-and-glyph-run-batching.md), [ADR-0190](../adr/0190-layer-composition-bounded-layers-and-transient-surfaces.md), [ADR-0211](../adr/0211-straight-srgb-color-contract-and-linear-premultiplication.md)).
- **[Architecture Implementation Status](architecture-implementation-status.md)** — Live capability closure ledger (ADR-0186 through ADR-0213) and current 2D rasterizer status.

User-facing rendering tasks belong in the [Tutorials](../tutorials/index.md) and [How-To Guides](../how-to/index.md).
