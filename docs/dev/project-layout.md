# Project Layout

## Source Tree

```text
.
├── Cargo.toml          Repository-root Cargo workspace (ADR-0163, ADR-0169)
├── Cargo.lock          Single Rust dependency graph lockfile
├── crates/             Rust crates (`optics-*`, `optics-*-sys`, `optics-build`) (ADR-0169, ADR-0176)
├── docs/               Tutorials, guides, reference, decisions, and dev docs
├── examples/           Standalone graphics examples
├── include/            Canonical umbrella C23 header <optics/optics.h> (ADR-0160)
├── libs/
│   ├── gfx/            Devices, surfaces, Canvas, indexed geometry, compute, effects
│   └── text/           Text shaping, layout metrics, glyph atlas
├── tools/              Tree-level checks, CI helpers and cross-compilation tools
├── tests/              Public stack tests, project checks and shared fixtures
├── meson.build         Root build orchestration
└── meson_options.txt   Repository-wide feature switches
```

## Ownership Boundaries

| Area | Public surface | Implementation | Tests | Examples |
|------|----------------|----------------|-------|----------|
| `gfx` | `libs/gfx/include/optics/gfx/` | `libs/gfx/src/` | `libs/gfx/tests/` | `examples/getting_started/` |
| `text` | `libs/text/include/optics/text.h` | `libs/text/src/` | `libs/text/tests/` | — |
| `optics` | `include/optics/optics.h` | Umbrella facade (`optics_dep`, ADR-0160/0164) | `tests/optics/` | — |

Each library exposes a Meson dependency object to the next layer. Code in one
library must not include another library's private `src/` headers.

## Finding the implementation

Use each library's Meson source list to check which code a target builds.
The following paths are relative to the library's `src/` directory.

| Change | Start here | Related responsibility |
|---|---|---|
| Surface creation, presentation or export | [Vulkan surfaces](../../libs/gfx/src/vulkan/surface/) | [Native drivers](../../libs/gfx/src/native/) implement the other platform paths. The device owns GPU object accounting. |
| Drawing or DisplayList transport | [Canvas primitives](../../libs/gfx/src/canvas/primitives.c) or [DisplayList codec](../../libs/gfx/src/canvas/display_list_codec.c) | [Vulkan canvas](../../libs/gfx/src/canvas/vulkan/) owns pass state, batching and tile dispatch. |
| Blur and shadow effects | [Pipelines and dispatch](../../libs/gfx/src/effect/effect.c) | [Transient image pools](../../libs/gfx/src/effect/pool.c) manage leases and separate memory budgets for intermediate and output images. [Promotion](../../libs/gfx/src/effect/promote.c) copies an output into a caller-owned image. |
| Paragraph layout | [Line breaking and caret mapping](../../libs/text/src/paragraph.c) | The [paragraph cache](../../libs/text/src/paragraph_cache.c) owns copies of complete geometry. Each request supplies paint and output buffers. |

## Rust Crates

The repository-root `Cargo.toml` is the single Cargo workspace. `crates/`
stands symmetric 1:1 with `libs/` and holds all `optics-*-sys` crates, safe
`optics-*` wrapper crates (with upper crates re-exporting their public
dependencies), and the shared `optics-build` helper (ADR-0163, ADR-0169,
ADR-0176). Cargo commands run from the repository root. See
[Rust bindings](../explanation/rust-bindings.md) for the crate map and
development commands.

In `optics-build`, checkout discovery, [Meson auto-builds](../../crates/optics-build/src/auto_build.rs)
and [linkage selection](../../crates/optics-build/src/link.rs) have separate entry points.

## Where New Files Go

- Add public declarations under the owning library's `include/` tree and
  implementation under its `src/` tree.
- Put library tests and local fixtures in `libs/<module>/tests/`. Group
  them by the feature under test, such as `canvas/` or `vulkan/`. Choose
  the [Meson suite](guides/testing.md#layer-contract) independently.
- Keep umbrella and cross-library contracts in `tests/optics/`, repository
  checks in `tests/project/` and reusable fixtures in `tests/support/`.
- Add standalone rendering demonstrations under `examples/getting_started/`.
  Windowed examples, UI showcases and the Android Activity belong to Portico
  under [ADR-0235](../adr/0235-optics-and-portico.md).
- Add FFI declarations and safe wrappers to the corresponding `optics-*` crate
  under `crates/` in the same change as a public C API update. Cargo workspace
  membership lives in the repository-root `Cargo.toml`.
- Place documentation by [audience and purpose](standards/documentation.md#placement).
- Apply the [decision criteria](../governance.md#decisions) before opening an ADR.

## Design References

- [Application architecture](../explanation/application-architecture.md)
- [ADR-0016: pure RHI and draw primitives](../adr/0016-pure-rhi-and-draw-primitives.md)
- [ADR-0023: unified monorepo build](../adr/0023-unified-monorepo-build.md)
