# Project Layout

## Source Tree

```text
.
├── Cargo.toml          Repository-root Cargo workspace (ADR-0163, ADR-0169)
├── Cargo.lock          Single Rust dependency graph lockfile
├── crates/             Rust crates (`optics-*`, `optics-*-sys`, `optics-build`) (ADR-0169, ADR-0176)
├── docs/               Tutorials, guides, reference, decisions, and dev docs
├── examples/           getting_started/, showcase/, and android/ applications (ADR-0171, ADR-0225)
├── include/            Canonical umbrella C23 header <optics/optics.h> (ADR-0160)
├── libs/
│   ├── gfx/            Native GPU RHI, 2D canvas, compute, effects
│   ├── text/           Text shaping, layout metrics, glyph atlas
│   ├── window/         Native window, event pump, frame cadence, platform services
│   ├── ui/             Headless UI engine (incl. header-only <optics/ui/motion.h>, ADR-0177)
│   └── app/            Application shell joining ui to window
├── tools/              Tree-level gates, CI helpers, developer probes
├── tests/              Public stack tests, project checks and shared fixtures
├── meson.build         Root build orchestration
└── meson_options.txt   Repository-wide feature switches
```

## Ownership Boundaries

| Area | Public surface | Implementation | Tests | Examples |
|------|----------------|----------------|-------|----------|
| `gfx` | `libs/gfx/include/optics/gfx/` | `libs/gfx/src/` | `libs/gfx/tests/` | `examples/getting_started/` |
| `text` | `libs/text/include/optics/text.h` | `libs/text/src/` | `libs/text/tests/` | `examples/showcase/` |
| `ui` | `libs/ui/include/optics/ui.h`, `libs/ui/include/optics/ui/` | `libs/ui/src/` | `libs/ui/tests/` | `examples/showcase/` |
| `window` | `libs/window/include/optics/window/` | `libs/window/src/` | `libs/window/tests/` | `examples/getting_started/` |
| `app` | `libs/app/include/optics/app.h` | `libs/app/src/` | `libs/app/tests/` | `examples/getting_started/` |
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
| UI invalidation | [Damage computation](../../libs/ui/src/render/damage.c) | [Paint bounds](../../libs/ui/src/render/paint_bounds.h) are shared with [command encoding](../../libs/ui/src/render/commands.c) and [snapshot capture](../../libs/ui/src/render/snapshot.c). [Frame orchestration](../../libs/ui/src/core/frame.c) determines when to refresh the damage cache. |
| Text editing | [Widget entry point](../../libs/ui/src/widgets/textedit/widget.c) | The model owns buffer edits and undo. Input interprets events, and the view resolves geometry and painting. |
| Window events or presentation | [Input](../../libs/window/src/input/) or [frame handoff](../../libs/window/src/frame/) | The native event loops live in `wayland/`, `win32/`, `cocoa/` and `android/`. Linux system services live in `linux/`. |
| Window and UI integration | [Application shell](../../libs/app/src/app.c) | The shell adapts the window host interface to a UI context. |

## Rust Crates

The repository-root `Cargo.toml` is the single Cargo workspace. `crates/`
stands symmetric 1:1 with `libs/` and holds all `optics-*-sys` crates, safe
`optics-*` wrapper crates (with upper crates re-exporting their public
dependencies), and the shared `optics-build` helper (ADR-0163, ADR-0169,
ADR-0176). Cargo commands run from the repository root. See
[Rust bindings](../explanation/rust-bindings.md) for the crate map and
development commands.

The safe UI and window crates re-export their public types at the crate
root. [Frame methods](../../crates/optics-ui/src/frame/) borrow a context,
[builders](../../crates/optics-ui/src/builders/) hold widget options, and
[snapshots](../../crates/optics-ui/src/snapshot.rs) own a retained publication.
In `optics-build`, checkout discovery, [Meson auto-builds](../../crates/optics-build/src/auto_build.rs)
and [linkage selection](../../crates/optics-build/src/link.rs) have separate entry points.

## Where New Files Go

- Add public declarations under the owning library's `include/` tree and
  implementation under its `src/` tree.
- Put library tests and local fixtures in `libs/<module>/tests/`. Group
  them by the feature under test, such as `canvas/` or `input/`. Choose
  the [Meson suite](guides/testing.md#layer-contract) independently.
- Keep umbrella and cross-library contracts in `tests/optics/`, repository
  checks in `tests/project/` and reusable fixtures in `tests/support/`.
- Add runnable demonstrations under `examples/getting_started/` for a
  single-concept starter, `examples/showcase/` for a multi-layer flagship
  application ([ADR-0171](../adr/0171-curated-examples-taxonomy-and-showcase-design-system.md)),
  or `examples/android/` for the Android NativeActivity host ([ADR-0225](../adr/0225-android-native-vulkan.md)).
- Add FFI declarations and safe wrappers to the corresponding `optics-*` crate
  under `crates/` in the same change as a public C API update. Cargo workspace
  membership lives in the repository-root `Cargo.toml`.
- Place documentation by [audience and purpose](standards/documentation.md#placement).
- Apply the [decision criteria](../governance.md#decisions) before opening an ADR.

## Design References

- [Application architecture](../explanation/application-architecture.md)
- [ADR-0016: pure RHI and draw primitives](../adr/0016-pure-rhi-and-draw-primitives.md)
- [ADR-0023: unified monorepo build](../adr/0023-unified-monorepo-build.md)
