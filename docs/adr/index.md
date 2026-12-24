# Architecture Decision Records

ADRs are numbered, append-only, and immutable once Accepted. To revise
a decision, write a new ADR and update the old one's status to
"Superseded by ADR-NNNN".

The [rendering architecture](0089-rendering-program-and-execution-plan.md)
in ADR-0089 through ADR-0094 defines a clean-break replacement without
compatibility forwarders. ADR-0089 records the exact replacement scope,
superseding ADR-0088 and amending earlier lifecycle and drawing contracts.
ADR-0094 is an ADR number, not the RFC-0094 referenced by earlier records.

The [curve-rendering program](0115-analytic-curve-kernel-single-geometry-authority.md)
in ADR-0115 through ADR-0117 defines a second clean break: curve geometry gains
one analytic authority, the canvas rasterizes analytic coverage instead of
sampled triangles, and the scene gains perspective-correct vector coverage.
It supersedes the tessellation authority (ADR-0005, ADR-0011, ADR-0014,
ADR-0113, ADR-0114) and the MSAA/coverage-bake anti-aliasing authority
(ADR-0071, ADR-0112).

Those superseded mechanisms are retired: no fill, stroke or draw reaches
ear clipping, stencil-then-cover or MSAA any more (ADR-0173 removed the last
copy). See [the implementation matrix](../dev/architecture-implementation-status.md)
for what is in the tree.

[ADR-0118](0118-coverage-strategy-placement-distance-fields-and-curve-kernel.md)
places the *other* half of the geometry model: closed-form distance fields for
the analytic primitive classes are a first-class peer of the curve kernel, not a
casualty of it, and a *baked* field is a deposited explicit opt-in rather than a
silent fallback. Its primitives have landed.

## Former module codenames

ADRs before ADR-0170 use the original codenames. They are history and keep
them; the current names are:

| Codename | Module | Codename | Module | Codename | Module |
|---|---|---|---|---|---|
| `flux` | `gfx` | `glyph` | `text` | `reticle` | `svg` *(retired, ADR-0174)* |
| `vista` | `scene` *(retired, ADR-0174)* | `prism` | `material` *(retired, ADR-0174)* | `transit` | `motion` *(absorbed into `ui`, ADR-0177)* |
| `iris` | `window` | `lens` | `ui` | `aperture` | `app` |

| #    | Title                                                                          | Status   |
|------|--------------------------------------------------------------------------------|----------|
| 0001 | [Project foundations](0001-project-foundations.md)                             | Accepted |
| 0002 | [Per-module device state via opaque slot + destroy hook](0002-per-module-device-state.md) | Accepted |
| 0003 | [Bindless handles pack binding type into the high bits](0003-bindless-handle-packing.md) | Accepted |
| 0004 | [Paint kind drives pipeline selection](0004-paint-kind-drives-pipeline.md)     | Accepted |
| 0005 | [Ear-clipping tessellator with stencil-then-cover deferred](0005-tessellator-scope.md) | Superseded by ADR-0011 |
| 0006 | [No runtime RHI; build-time backend selection if ever needed](0006-no-runtime-rhi.md) | Accepted (amended by [0212](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)) |
| 0007 | [Hand-rolled Vulkan slab allocator (no VMA)](0007-vk-slab-allocator.md)         | Accepted (amended by [0020](0020-gpu-memory-production-hardening.md)) |
| 0008 | [Image-effect pipeline as the home for blur and friends](0008-image-effect-pipeline.md) | Accepted |
| 0009 | [Canvas sample count joins the pipeline-cache key](0009-canvas-msaa-pipeline-key.md) | Superseded by ADR-0071 |
| 0010 | [Glyph-blit primitive — text rendering at the canvas seam](0010-glyph-blit-primitive.md) | Accepted |
| 0011 | [Hole-bridging ear-clipping tessellator](0011-hole-bridging-tessellator.md) | Superseded by ADR-0115 |
| 0012 | [Phong lighting parameters ride a transient buffer-device-address block](0012-phong-light-transient-block.md) | Accepted |
| 0013 | [Offscreen rendering is a surface mode, not a new object](0013-offscreen-surface.md) | Accepted |
| 0014 | [Stencil-then-cover fallback for self-intersecting fills](0014-stencil-then-cover.md) | Superseded by [ADR-0115](0115-analytic-curve-kernel-single-geometry-authority.md) |
| 0015 | [Text layering — Layer-0 shaping in libflux, Layer-1 layout in flux-text-layout](0015-text-layering.md) | Superseded by ADR-0016 |
| 0016 | [Pure RHI and draw primitives — text and scene content move to sibling libraries](0016-pure-rhi-and-draw-primitives.md) | Accepted |
| 0017 | [Canvas render-target capture for real backdrop effects](0017-canvas-render-target-capture.md) | Accepted |
| 0018 | [Meson subprojects for the flux + lens + iris stack](0018-obsolete-iris-meson-subprojects.md) | Superseded by ADR-0023 |
| 0019 | [Canvas rendering backend seam + software (CPU) backend](0019-canvas-backend-seam-and-cpu-backend.md) | Accepted |
| 0020 | [GPU memory production hardening (amends ADR-0007)](0020-gpu-memory-production-hardening.md) | Accepted (item 5 amended by [0021](0021-batched-uploads-and-quiescent-waits.md)) |
| 0021 | [Batched uploads, surface-scoped quiescent waits, prefers-dedicated floor](0021-batched-uploads-and-quiescent-waits.md) | Accepted |
| 0022 | [Deferred upload submission (amends ADR-0021 item 1)](0022-deferred-upload-submission.md) | Accepted |
| 0023 | [Unified monorepo build](0023-unified-monorepo-build.md) | Accepted |
| 0024 | [Lens project foundations](0024-lens-foundations.md) | Accepted |
| 0025 | [Lens draws only through \<flux/canvas.h\>](0025-lens-draws-through-flux-canvas.md) | Accepted |
| 0026 | [Lens widget identity — FNV-1a hashing over an id stack](0026-lens-id-system.md) | Accepted |
| 0027 | [Lens retained store — open-addressing id→node map with ENTERING/STABLE/LEAVING GC](0027-lens-retained-store.md) | Accepted |
| 0028 | [Lens two-phase flexbox layout (measure / arrange)](0028-lens-flexbox-layout.md) | Accepted (amended by [0060](0060-lens-single-tree-placement-and-z-bands.md)) |
| 0029 | [Lens interaction model — prev-frame geometry, one-frame hit-test latency](0029-lens-interaction-model.md) | Accepted (amended 2026-08-10; extended by [0213](0213-semantic-interaction-feedback-seam.md)) |
| 0030 | [Lens damage / redraw tracking — deferred, full-tree repaint today](0030-lens-damage-tracking.md) | Accepted (Decision 3 formally superseded by [0123](0123-layered-compositing-subsurfaces-and-damage-tracking.md)) |
| 0031 | [Lens symbol namespaces — public `lens_*`, internal `lensi_*`](0031-lens-symbol-namespaces.md) | Accepted |
| 0032 | [Lens theme token system — sized struct with ABI guard](0032-lens-theme-tokens.md) | Accepted |
| 0033 | [Lens text seam — draw and shape through flux-text, no in-tree font engine](0033-lens-text-seam.md) | Accepted |
| 0034 | [Lens text measurement — host port + monospace fallback](0034-lens-text-measurement.md) | Accepted |
| 0035 | [Lens accessibility semantic tree — per-node records and post-end walk](0035-lens-accessibility-tree.md) | Accepted (amended by [0060](0060-lens-single-tree-placement-and-z-bands.md)) |
| 0036 | [Lens input / clipboard / IME — host-supplied, size-guarded ABI](0036-lens-input-clipboard-ime.md) | Accepted |
| 0037 | [Lens overlay layers — transient overlays + persistent floating panels](0037-lens-overlay-layers.md) | Superseded by ADR-0060 |
| 0038 | [Lens node state GC — 8-frame grace window for leaving nodes](0038-lens-node-state-gc.md) | Accepted (amended by [0198](0198-retained-state-destructors-and-reachable-routes.md)) |
| 0039 | [Lens modal dialog — centered overlay + backdrop + Tab focus trap](0039-lens-modal-dialog.md) | Superseded by ADR-0082 |
| 0040 | [Lens menus — menubar, context menu, submenu, items (hover-dwell)](0040-lens-menus.md) | Superseded by ADR-0082 |
| 0041 | [Lens resizable split panel — persisted ratio, draggable divider](0041-lens-resizable-split.md) | Superseded by ADR-0082 |
| 0042 | [Lens virtualized table / data grid](0042-lens-virtualized-table.md) | Superseded by ADR-0082 |
| 0043 | [Iris project foundations — L3 application toolkit](0043-iris-foundations.md) | Accepted |
| 0044 | [Iris backend compile-time selection](0044-iris-backend-selection.md) | Accepted |
| 0045 | [Iris host resource lifecycle callbacks](0045-iris-host-resource-lifecycle.md) | Accepted |
| 0046 | [Liquid glass as a convex-lens material](0046-liquid-glass-convex-lens-model.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0047 | [Caller-owned policy boundary for flux effects](0047-caller-owned-policy-boundary-for-flux-effects.md) | Superseded by ADR-0063 |
| 0048 | [Textured surface materials and core images](0048-textured-surface-materials-and-core-images.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0049 | [Strict DRM identity for Vulkan device selection](0049-strict-drm-vulkan-device-selection.md) | Accepted |
| 0050 | [Single-body liquid-glass focus field](0050-single-body-liquid-glass-focus-field.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0051 | [Independent rounded image clip for composed previews](0051-independent-rounded-image-clip.md) | Accepted |
| 0052 | [flux platform abstraction layer + Linux-only dma-buf gate](0052-flux-platform-layer-and-dmabuf-gate.md) | Accepted |
| 0053 | [Shader embedding — C23 #embed with generated-header fallback](0053-shader-embed-fallback.md) | Superseded by ADR-0173 |
| 0054 | [Font discovery as a platform layer (fontconfig / DirectWrite / CoreText)](0054-font-discovery-platform-layer.md) | Accepted |
| 0055 | [Callback-driven watch APIs + the backend wakeup seam](0055-watch-apis-and-wakeup-seam.md) | Accepted |
| 0056 | [Win32 + Cocoa backends and the MoltenVK baseline](0056-win32-cocoa-backends-and-moltenvk.md) | Accepted (Decision 2 superseded by [0122](0122-compositor-driven-presentation-pacing.md); amended by [0202](0202-platform-support-tiers-and-thin-backends.md), [0212](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)) |
| 0057 | [Paste drain and caret rect for app-owned editing surfaces](0057-paste-drain-and-caret-rect-for-app-surfaces.md) | Accepted |
| 0058 | [Lens widget state bitflags and per-instance styles](0058-lens-widget-state-and-instance-styles.md) | Accepted (amended by ADR-0061) |
| 0059 | [Lens widget skins — emission as a replaceable function](0059-lens-widget-skins.md) | Accepted (extended by ADR-0061) |
| 0060 | [Lens single-tree placement and z bands — place/band supersedes parallel overlay roots](0060-lens-single-tree-placement-and-z-bands.md) | Accepted |
| 0061 | [Lens style cascade and the mechanism / neutral-default / flavor rule](0061-lens-style-cascade-mechanism-neutral-flavor.md) | Accepted |
| 0062 | [Bidirectional accessibility — a11y action invocation and text-changed events](0062-lens-bidirectional-a11y-action-and-text-changed.md) | Accepted |
| 0063 | [Liquid glass moves to the prism material library](0063-liquid-glass-material-library.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0064 | [Host-controlled caret and selection for lens_textfield](0064-lens-textfield-host-caret-selection.md) | Accepted |
| 0065 | [Per-group material overrides and backdrop statistics](0065-per-group-overrides-and-backdrop-stats.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0066 | [Keyboard cursor, icons, and host-owned selection for lens_table](0066-lens-table-keyboard-icons-host-selection.md) | Accepted |
| 0067 | [Wayland text-input depth — key repeat, compose, per-widget IME sessions](0067-wayland-text-input-depth.md) | Accepted |
| 0068 | [Frame-scoped, node-stamped opacity for lens](0068-lens-frame-scoped-node-stamped-opacity.md) | Accepted |
| 0069 | [Color management — parametric color spaces, scRGB working space, explicit output transform](0069-color-management.md) | Accepted (amended by ADR-0070) |
| 0070 | [ICC profile support — in-tree C parser over vendored skcms](0070-icc-in-tree-parser.md) | Accepted |
| 0071 | [Pass-scoped canvas antialiasing policy](0071-pass-scoped-canvas-antialiasing.md) | Superseded by [ADR-0116](0116-coverage-contract-canvas-rasterization.md) |
| 0072 | [Long-session resource governance — bounded queues, O(1) eviction, live-list GC](0072-long-session-resource-governance.md) | Accepted |
| 0073 | [Widget-kind extension range and the user-widget contract](0073-lens-user-widget-kind-range.md) | Accepted |
| 0074 | [Effect intake path — new visual operators and where choreography never enters](0074-effect-intake-path.md) | Accepted |
| 0075 | [System accessibility preferences — lens executes, iris observes, the OS owns](0075-system-accessibility-preferences.md) | Accepted |
| 0076 | [Per-shape paint runs for runtime SVG icons](0076-lens-icon-paint-runs.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0077 | [The `anim` motion vocabulary library — provable math, host-owned clocks](0077-anim-motion-vocabulary-library.md) | Superseded by [0177](0177-absorb-motion-into-ui.md) |
| 0078 | [Ghost replay — the render surface for leave animations](0078-lens-ghost-replay-leave-surface.md) | Accepted |
| 0079 | [Layered backdrop material — frost beneath glass in one dispatch](0079-layered-backdrop-material.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0080 | [Explicit offscreen composition graph above flux](0080-explicit-offscreen-composition-graph.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0081 | [Lens unified fluent flex containers and component orthogonality](0081-lens-unified-fluent-flex-containers-and-component-orthogonality.md) | Accepted |
| 0082 | [Lens minimal orthogonal components and single descriptor API](0082-lens-minimal-orthogonal-components-and-single-descriptor-api.md) | Accepted |
| 0083 | [Flux orthogonal shape-paint model and full C23 baseline](0083-flux-orthogonal-shape-paint-model-and-c23-baseline.md) | Accepted |
| 0084 | [Iris tripartite architecture and C23 app-opts descriptor](0084-iris-tripartite-architecture-and-c23-app-opts.md) | Accepted |
| 0085 | [Lens borrowed-string registry — always-on debug borrow checker](0085-lens-borrowed-string-registry.md) | Accepted |
| 0086 | [Cross-platform drag-and-drop subsystem](0086-cross-platform-drag-and-drop-subsystem.md) | Accepted |
| 0087 | [Flux architecture consistency, lifecycle contracts, and orthogonal refactoring](0087-flux-architecture-consistency-lifecycle-and-orthogonal-refactoring.md) | Superseded by ADR-0095 (amended in part by [0089](0089-rendering-program-and-execution-plan.md) first) |
| 0088 | [Optics clean-break architecture — immutable display lists, orthogonal brushes, and transient graphs](0088-optics-clean-break-architecture-display-lists-orthogonal-brushes-and-transient-graphs.md) | Superseded by [ADR-0089](0089-rendering-program-and-execution-plan.md) through [ADR-0094](0094-lens-scene-snapshots-and-invalidation.md) |
| 0089 | [Rendering programs and dependency-driven execution](0089-rendering-program-and-execution-plan.md) | Accepted |
| 0090 | [DisplayList snapshots and resource ownership](0090-display-list-resource-ownership.md) | Accepted |
| 0091 | [Drawing, group composition, and explicit effects](0091-drawing-group-and-effect-semantics.md) | Accepted |
| 0092 | [Resource planning, synchronization, and retirement](0092-resource-planning-and-retirement.md) | Accepted |
| 0093 | [C state contracts and Rust execution sessions](0093-c-state-contracts-and-rust-sessions.md) | Accepted |
| 0094 | [Lens scene snapshots and explicit invalidation](0094-lens-scene-snapshots-and-invalidation.md) | Accepted |
| 0095 | [Flux public contract convergence](0095-flux-public-contract-convergence.md) | Accepted (supersedes ADR-0087; refines ADR-0091, ADR-0093) |
| 0096 | [Prism Mica foundation material — screen-anchored wallpaper composite](0096-prism-mica-foundation-material.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0097 | [Canonical example taxonomy, legacy pruning, and lifecycle governance](0097-canonical-example-taxonomy-and-governance.md) | Accepted |
| 0098 | [Developer tooling taxonomy, architecture guardrails, and unified verification](0098-developer-tooling-and-architecture-guardrails.md) | Superseded by [ADR-0126](0126-developer-tooling-domain-modularization-and-unified-optics-cli.md) |
| 0099 | [Desktop platform integration — extended function keys, focus activation, and MIME clipboard interop](0099-desktop-integration-fkeys-activation-and-clipboard.md) | Accepted |
| 0100 | [Liquid Glass dual-rim TIR and screen-space environmental optics](0100-liquid-glass-dual-rim-and-screen-space-environmental-optics.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0101 | [Physical Sampling Governor and Bounded Material Dispatch](0101-physical-sampling-governor-and-bounded-material-dispatch.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0102 | [Decoupled Dielectric Optics, Contact Ambient Occlusion, and Uncompromised Material Contrast](0102-uncompromised-dielectric-optics-and-contact-ao.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0103 | [Platform-Agnostic Accessibility Bridge, Asynchronous Transport, and Lazy Screen-Reader Activation](0103-platform-agnostic-accessibility-bridge-and-lazy-activation.md) | Accepted |
| 0104 | [Lens unified orthogonal 2D grid and 1D flex layout subsystem](0104-lens-unified-orthogonal-2d-grid-and-1d-flex-layout.md) | Accepted |
| 0105 | [Lens flow wrap and stack in-tree layout subsystems and semantic surface tokens](0105-lens-flow-wrap-and-stack-layout-and-surface-tokens.md) | Accepted |
| 0106 | [Monorepo Identity Unification — glyph, vista, and transit](0106-monorepo-identity-unification-glyph-vista-transit.md) | Accepted |
| 0107 | [Iris pre-lens event seam — ordered iris_event interception before snapshot folding](0107-iris-pre-lens-event-seam.md) | Accepted |
| 0108 | [Motion Sub-stepping Integration and Render Target Bucket Allocation for Realtime Animation Safety](0108-motion-substepping-and-render-target-bucket-allocation.md) | Accepted |
| 0109 | [Premultiplied Command Opacity Modulation, Scissor-Bounded Vulkan Layer Passes, and GPU Glyph Run Batching](0109-premultiplied-command-opacity-scissor-bounded-layers-and-glyph-run-batching.md) | Accepted (color storage amended by [0211](0211-straight-srgb-color-contract-and-linear-premultiplication.md)) |
| 0110 | [Frame-Slot Abandonment Without Ring Advance and Region-Clamped Backdrop Sampling](0110-frame-slot-abandonment-without-ring-advance.md) | Accepted |
| 0111 | [Lens Runtime SVG Mixed Paint Runs and Orthogonal Icon Sizing](0111-lens-runtime-svg-mixed-paint-runs-and-orthogonal-icon-sizing.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0112 | [Device-Resolution Icon Coverage Masks and Explicit Supersampling for the Software Rasteriser](0112-device-resolution-icon-coverage-masks.md) | Superseded as the default by [ADR-0116](0116-coverage-contract-canvas-rasterization.md); technique deposited as an explicit opt-in by [ADR-0118](0118-coverage-strategy-placement-distance-fields-and-curve-kernel.md) |
| 0113 | [Convex fast-path tessellation and winding-robust convexity test](0113-convex-fast-path-tessellation.md) | Superseded by [ADR-0115](0115-analytic-curve-kernel-single-geometry-authority.md) |
| 0114 | [Incremental non-convex candidate list for ear clipping](0114-ear-clip-candidate-list.md) | Superseded by [ADR-0115](0115-analytic-curve-kernel-single-geometry-authority.md) |
| 0115 | [Analytic curve kernel — one geometry authority for Bézier fills and strokes](0115-analytic-curve-kernel-single-geometry-authority.md) | Accepted |
| 0116 | [Coverage-contract canvas rasterization — analytic coverage backends, MSAA retired](0116-coverage-contract-canvas-rasterization.md) | Accepted |
| 0117 | [Perspective-correct vector coverage in the scene material system](0117-perspective-correct-scene-vector-coverage.md) | Accepted |
| 0118 | [Coverage strategy placement — closed-form distance fields as a peer of the curve kernel](0118-coverage-strategy-placement-distance-fields-and-curve-kernel.md) | Accepted |
| 0119 | [Coverage-seam migration — staged plan, acceptance harness first](0119-coverage-seam-migration-staged-plan.md) | Accepted as a plan (no implementation claimed) |
| 0120 | [GPU analytic coverage — tile-compute plan for a modern 2D rasterizer](0120-gpu-analytic-coverage-tile-compute-plan.md) | Accepted as a plan (no implementation claimed) |
| 0121 | [Algorithm vault and unified analytic vector infrastructure](0121-algorithm-vault-and-unified-analytic-vector-infrastructure.md) | Accepted |
| 0122 | [Compositor-driven presentation pacing and hardware-locked display synchronization](0122-compositor-driven-presentation-pacing.md) | Superseded by [ADR-0187](0187-presentation-timing-pulse-contract.md) (the Win32/Cocoa display-link and projected-present claims were never implemented) |
| 0123 | [Multi-layer compositing, hardware subsurfaces, and incremental damage presentation](0123-layered-compositing-subsurfaces-and-damage-tracking.md) | Superseded by [ADR-0190](0190-layer-composition-bounded-layers-and-transient-surfaces.md) (incremental damage landed; the subsurface claim did not) |
| 0124 | [Decoupled dual-thread UI and presentation engine](0124-dual-thread-ui-and-presentation-pipeline.md) | Accepted (landed across Wayland, Win32, Cocoa) |
| 0125 | [DocGov Decoupling, Standards Consolidation, and Documentation Modernization](0125-docgov-decoupling-standards-consolidation-and-documentation-modernization.md) | Accepted |
| 0126 | [Developer Tooling Domain Modularization and Unified Optics CLI](0126-developer-tooling-domain-modularization-and-unified-optics-cli.md) | Accepted |
| 0127 | [Decoupled Host Canvas Recording and Hardware-Locked Presentation Pacing](0127-decoupled-host-canvas-recording-and-pull-driven-presentation-pacing.md) | Accepted |
| 0128 | [Lens box model orthogonality, legacy layout cleanup, and C23 baseline](0128-lens-box-model-orthogonality-legacy-layout-cleanup-and-c23-baseline.md) | Accepted (renumbered from the duplicate 0085) |
| 0129 | [The observation plane — one allocation ledger, scope tags, and the end of ad-hoc leak triage](0129-observation-plane-and-resource-ledger.md) | Accepted |
| 0130 | [Leak coverage is a mechanical gate — no resource kind ships without a drain assertion](0130-leak-coverage-mechanical-gate.md) | Accepted |
| 0131 | [Bindless slots carry an occupancy bitmap — a double release is an error, not a silent alias](0131-bindless-slot-occupancy-bitmap.md) | Accepted |
| 0132 | [Debug names are ledger-derived per-instance handles, not stack-buffer snprintf](0132-ledger-derived-debug-names.md) | Accepted |
| 0133 | [Pass labels ride the frame pass seam; the CPU backend is a no-op, not a special case](0133-pass-labels-on-the-frame-pass-seam.md) | Accepted |
| 0134 | [Material and scene ownership is attributed to its own library, not to flux](0134-material-and-scene-attribution.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0135 | [Host allocation is attributed — flux_device_alloc carries owner and kind, and the contract is finally tested](0135-host-allocation-attribution-and-contract.md) | Accepted (breaks the allocator ABI intentionally) |
| 0136 | [Device-less by design — the process icon registry and its parser, with a closed marker vocabulary](0136-device-less-by-design.md) | Accepted |
| 0137 | [Caller-declared content revisions for prism backdrop-layer output caching](0137-caller-declared-backdrop-layer-revisions.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0138 | [Unified Tracy profiler telemetry and zero-overhead C23 instrumentation facade](0138-unified-tracy-profiler-telemetry-and-c23-facade.md) | Accepted |
| 0139 | [Footprint-sized material slabs, batched body dispatch, and the prism_material_output contract](0139-footprint-sized-material-slabs-and-batched-dispatch.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0140 | [Prism slab convergence — migrating Frosted, Acrylic, and Mica to footprint-quantized slabs](0140-prism-slab-convergence-frosted-acrylic-mica.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0141 | [Material compute pipeline pre-warming, cold-start hitch elimination, and headless performance governance](0141-material-compute-pipeline-prewarming-and-headless-performance-governance.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0142 | [Prism-rs safe descriptor modernization, material warmup options, and caller-declared revision caching](0142-prism-rs-descriptor-modernization-warmup-revision.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0143 | [Regional frame damage as a rect list, and paint-bounds localization](0143-regional-damage-rect-lists-and-paint-bounds-localization.md) | Accepted |
| 0144 | [Never partial-paint a swapchain — damage-rect passes and departed subtrees](0144-partial-paint-requires-complete-image.md) | Accepted (swapchain clause superseded by [0149](0149-damage-scoped-windowed-frames.md)) |
| 0145 | [Wayland listener slots are a pinned, mechanically verified contract](0145-wayland-listener-slot-contract.md) | Accepted |
| 0146 | [Composed layers advance in lockstep — synchronized subsurfaces, single present point](0146-composed-layers-advance-in-lockstep.md) | Superseded by [ADR-0190](0190-layer-composition-bounded-layers-and-transient-surfaces.md) |
| 0147 | [Deferred effect passes — register, require, flush, prune](0147-deferred-effect-passes.md) | Accepted |
| 0148 | [A distance field owns its derivative — analytic normals, pow-free fields, one evaluation](0148-sdf-derivative-co-location-analytic-normals.md) | Accepted |
| 0149 | [Damage-scoped frames on a windowed surface — content image and write-epoch history](0149-damage-scoped-windowed-frames.md) | Accepted (host damage contract amended by [0205](0205-window-presenters-record-damage-in-the-gfx-ledger.md)) |
| 0150 | [SVG is a document compiler, not a rendering feature — one library owns the format, every consumer links it](0150-svg-vector-document-compiler.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0151 | [A caret blink is a phase, not a level — lens owns the clock, the host forwards the edge](0151-caret-blink-is-a-phase-not-a-level.md) | Accepted |
| 0152 | [An ease must terminate — settled values snap, and a poll cap bounds only what can wake it](0152-an-ease-must-terminate.md) | Accepted |
| 0153 | [A binding must carry the library's diagnostic, not just its result code](0153-a-binding-carries-the-library-diagnostic.md) | Accepted |
| 0154 | [Pairwise-disjoint damage decomposition, single-pass output blits, and idempotent UNORM8 output dither](0154-pairwise-disjoint-damage-and-idempotent-output-dither.md) | Accepted |
| 0155 | [Frame damage is a native epoch ledger, not a caller-side per-image history](0155-frame-damage-is-a-native-epoch-ledger.md) | Accepted |
| 0156 | [Slang-first shader architecture — retiring GLSL, modular device code, and clean-break SPIR-V compilation](0156-slang-first-shader-architecture.md) | Accepted (amended by [0210](0210-retire-optics-sc-and-pure-spirv-shader-boundary.md), [0212](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)) |
| 0157 | [DisplayList serialization is a versioned byte protocol with caller-owned resource IDs](0157-display-list-serialization-protocol.md) | Accepted |
| 0158 | [Transit is a header-only vocabulary — zero shared object, pure inline math, and FFI elimination](0158-transit-header-only-and-zero-so-motion-vocabulary.md) | Superseded by [0177](0177-absorb-motion-into-ui.md) |
| 0159 | [Unified Cargo Workspace and Optics Facade Bindings](0159-unified-cargo-workspace-and-optics-facade-bindings.md) | Accepted |
| 0160 | [Unified Optics C Facade and Umbrella Distribution](0160-unified-optics-c-facade-and-umbrella-distribution.md) | Accepted |
| 0161 | [Reticle Vector Compiler and Vista Subsystem Boundary](0161-reticle-vector-compiler-and-vista-boundary.md) | Superseded by [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) |
| 0162 | [Layered Test Architecture: One Harness, Three Layers, Public-API E2E](0162-layered-test-architecture-one-harness-three-layers-public-api-e2e.md) | Accepted |
| 0163 | [Repository-Root Cargo Workspace and a Honest Git-Dependency Boundary](0163-repository-root-cargo-workspace.md) | Accepted |
| 0164 | [Umbrella Feature Detection Uses Distribution Flags, Not Host Header Probing](0164-umbrella-feature-detection-flags.md) | Accepted |
| 0165 | [Single Opts Descriptor Migration by Library](0165-single-opts-descriptor-migration-by-library.md) | Accepted |
| 0166 | [One-Way Library Graph and Enforced Invariants](0166-one-way-library-graph-and-enforced-invariants.md) | Accepted |
| 0167 | [A scoped frame clip follows placed overlays — the clip a chrome strip needs is not a parent viewport](0167-scoped-frame-clip-follows-placed-overlays.md) | Accepted |
| 0168 | [Exported dma-buf images carry a lease](0168-exported-dmabuf-image-leases.md) | Accepted |
| 0169 | [Repository-Root `crates/` Layout, `optics-*` Crate Namespace, and Shared `optics-build` Helper](0169-root-crates-layout-optics-namespace-and-shared-build.md) | Accepted |
| 0170 | [Semantic Module Naming and Unified `optics` Namespace](0170-semantic-module-naming-and-optics-namespace.md) | Accepted |
| 0171 | [Curated Examples Taxonomy and Showcase Design System](0171-curated-examples-taxonomy-and-showcase-design-system.md) | Accepted |
| 0172 | [Zero-Stutter Public C API and Clean `window` vs. `app` Runtime Boundary](0172-zero-stutter-api-and-window-app-boundary.md) | Accepted |
| 0173 | [Retire the algorithm vault and compatibility scaffolding; strokes as coverage contours](0173-retire-vault-and-compat-scaffolding-strokes-as-contours.md) | Accepted |
| 0174 | [Pure Graphics & UI Core — Retire Format Parsers, 3D Scene, Branded Materials, and Bundled Icon Packs](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) | Accepted |
| 0175 | [Per-Corner Analytic Squircle SDF, Unified RRect Geometry, and Single-Representation UI Corner Radii](0175-per-corner-analytic-squircle-sdf-and-unified-corner-radii.md) | Accepted |
| 0176 | [Retire the Rust `optics` Facade Crate in Favor of Direct `optics-*` Crates](0176-retire-rust-optics-facade-crate.md) | Accepted |
| 0177 | [Absorb Motion Vocabulary into `ui` — Five-Library Stack, Unified Easing, and Zero-Ceremony Header](0177-absorb-motion-into-ui.md) | Accepted |
| 0178 | [Host-Surface Presentation Integrity, Atomic Wayland Commits, Native Fractional Scaling, and Custom-Surface IME](0178-host-surface-presentation-integrity-and-wayland-fractional-ime.md) | Accepted |
| 0179 | [Multi-Page Glyph Atlas Coherence, Five-Tier CSS Font Weights, and Safe Rust Recording APIs](0179-multi-page-atlas-coherence-and-five-tier-font-weights.md) | Accepted |
| 0180 | [Compositional UI Expressiveness — Per-Edge Insets, Selective Borders, Ellipsis Overflow, and Analytic Drop Shadows](0180-ui-compositional-expressiveness-insets-edges-ellipsis-shadow.md) | Accepted |
| 0181 | [First-Class Compositional DisplayList Viewports (`optics_ui_viewport`) — Unified Scene Graph Over Chrome and Custom Surfaces](0181-first-class-compositional-display-list-viewports.md) | Accepted |
| 0182 | [Publish the bindless descriptor contract and the custom-effect seam](0182-published-bindless-contract-and-custom-effect-seam.md) | Accepted (amended by [0210](0210-retire-optics-sc-and-pure-spirv-shader-boundary.md)) |
| 0183 | [Retired capability claims — superseded ADRs, a purity gate with teeth, and no stale example inventory](0183-retired-capability-claims.md) | Accepted |
| 0184 | [Presenter-side surface continuity and theme-background damage integrity](0184-presenter-surface-continuity-and-background-damage.md) | Accepted |
| 0185 | [Text containment: runs never paint outside their box, and text edits scroll inside a clipped viewport](0185-text-containment-and-text-edit-viewport.md) | Accepted |
| 0186 | [Paragraph layout: one line-breaking authority inside text](0186-paragraph-layout-single-line-breaking-authority.md) | Accepted (stages 1–3: label, soft-wrapped textedit, per-gap justification, pair-table conformance) |
| 0187 | [Presentation timing: one pulse contract, real sources, and an honest degradation](0187-presentation-timing-pulse-contract.md) | Accepted (supersedes [0122](0122-compositor-driven-presentation-pacing.md); stage 1 landed, present-timing bundle pending) |
| 0188 | [The interaction-patterns layer and a navigation stack with focus restoration](0188-interaction-patterns-and-navigation-stack.md) | Accepted (amended by [0198](0198-retained-state-destructors-and-reachable-routes.md)) |
| 0189 | [A public introspection contract and a runtime developer inspector](0189-introspection-contract-and-runtime-inspector.md) | Superseded by [ADR-0195](0195-runtime-devtools-architecture-and-gating.md) |
| 0190 | [Layer composition — one surface, bounded layers, transient surfaces](0190-layer-composition-bounded-layers-and-transient-surfaces.md) | Accepted (supersedes [0123](0123-layered-compositing-subsurfaces-and-damage-tracking.md), [0146](0146-composed-layers-advance-in-lockstep.md)) |
| 0191 | [Capability answers are compile-time truth; a11y reaches platform parity](0191-capability-truth-and-accessibility-parity.md) | Accepted |
| 0192 | [One widget paradigm: declarative belongs to the bindings, not the C core](0192-one-widget-paradigm-declarative-boundary.md) | Accepted |
| 0193 | [Append-Only Atlas Images, Batched Text Recording Flushes, and Atomic Scale Updates](0193-append-only-atlas-images-and-batched-text-flushes.md) | Accepted |
| 0194 | [Text-Scaled Control Metrics and Single-Row Stretched Grid Tracks](0194-text-scaled-control-metrics-and-single-row-grid-tracks.md) | Accepted |
| 0195 | [Runtime DevTools architecture, compile-time gating, platform-idiomatic activation, and zero-damage visual overlays](0195-runtime-devtools-architecture-and-gating.md) | Accepted (supersedes [0189](0189-introspection-contract-and-runtime-inspector.md)) |
| 0196 | [A field is one widget, and a theme is a literal palette](0196-a-field-is-one-widget-and-themes-are-literal.md) | Accepted (amends [0105](0105-lens-flow-wrap-and-stack-layout-and-surface-tokens.md), [0061](0061-lens-style-cascade-mechanism-neutral-flavor.md)) |
| 0197 | [Shader support is three layers — contract, offline compiler, runtime artifact consumer](0197-shader-support-three-layer-contract-and-offline-compiler.md) | Superseded by [0210](0210-retire-optics-sc-and-pure-spirv-shader-boundary.md) |
| 0198 | [Retained state has a destructor, and navigation reports the routes it can reach](0198-retained-state-destructors-and-reachable-routes.md) | Accepted (amends [0038](0038-lens-node-state-gc.md), [0188](0188-interaction-patterns-and-navigation-stack.md)) |
| 0199 | [Shader contracts are complete: vertex inputs, colour outputs, and every layout is tied to the artifact](0199-shader-contract-completion-vertex-output-and-layout-ties.md) | Superseded by [0210](0210-retire-optics-sc-and-pure-spirv-shader-boundary.md) |
| 0200 | [The recording frame describes its own target](0200-frame-target-info-and-caller-owned-pipeline-starter.md) | Accepted (extends [0149](0149-damage-scoped-windowed-frames.md)) |
| 0201 | [Planar YCbCr and multi-plane dma-buf import](0201-planar-ycbcr-and-multi-plane-dmabuf-import.md) | Accepted |
| 0202 | [Platform support is a tier CI proves; backends translate, shared code decides](0202-platform-support-tiers-and-thin-backends.md) | Accepted (amends [0056](0056-win32-cocoa-backends-and-moltenvk.md), [0107](0107-iris-pre-lens-event-seam.md), [0195](0195-runtime-devtools-architecture-and-gating.md); amended by [0212](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)) |
| 0203 | [Widget identity follows meaning, frame diagnostics are typed, and bindings cannot drift](0203-identity-rule-typed-frame-diagnostics-and-binding-parity.md) | Accepted (amends [0026](0026-lens-id-system.md), [0034](0034-lens-text-measurement.md), [0060](0060-lens-single-tree-placement-and-z-bands.md)) |
| 0204 | [Styled text spans: one paragraph, many styles, runs in visual order](0204-styled-text-spans.md) | Accepted (amends [0186](0186-paragraph-layout-single-line-breaking-authority.md)) |
| 0205 | [Window presenters record their damage in the gfx ledger; the WSI is the only compositor damage channel](0205-window-presenters-record-damage-in-the-gfx-ledger.md) | Accepted (amends [0149](0149-damage-scoped-windowed-frames.md)) |
| 0206 | [Retain coherent upload buffers across image updates](0206-retained-upload-buffers.md) | Accepted |
| 0207 | [Measure graphics upload batches separately from frame commands](0207-upload-batch-timestamps.md) | Accepted |
| 0208 | [Runtime Custom Font Family Registration and Extensible `FontFamily` Handles](0208-custom-font-family-registration.md) | Accepted |
| 0209 | [Prefer HOST_CACHED memory for retained upload buffers with explicit flush](0209-host-cached-upload-buffers-with-explicit-flush.md) | Accepted (amends [0206](0206-retained-upload-buffers.md)) |
| 0210 | [Retire `optics-sc` and enforce a pure SPIR-V shader boundary](0210-retire-optics-sc-and-pure-spirv-shader-boundary.md) | Accepted (supersedes [0197](0197-shader-support-three-layer-contract-and-offline-compiler.md), [0199](0199-shader-contract-completion-vertex-output-and-layout-ties.md)) |
| 0211 | [Straight sRGB `optics_gfx_color` Contract and Linear-Light Premultiplication](0211-straight-srgb-color-contract-and-linear-premultiplication.md) | Accepted (amends [0109](0109-premultiplied-command-opacity-scissor-bounded-layers-and-glyph-run-batching.md)) |
| 0212 | [Native platform GPU backends (Vulkan / D3D12 / Metal) and cross-native shader ABI](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md) | Accepted (amends [0006](0006-no-runtime-rhi.md), [0056](0056-win32-cocoa-backends-and-moltenvk.md), [0202](0202-platform-support-tiers-and-thin-backends.md)) |
| 0213 | [Semantic Interaction Feedback Seam: Bounded UI Feedback Ring and App-Level Sink](0213-semantic-interaction-feedback-seam.md) | Accepted (extends [0029](0029-lens-interaction-model.md), [0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md), [0191](0191-capability-truth-and-accessibility-parity.md)) |
| 0214 | [Explicit sample representation for planar video](0214-video-sample-representation.md) | Accepted (amends [0069](0069-color-management.md)) |
| 0215 | [WASI Canvas and a compile-time WebGPU driver](0215-wasi-canvas-and-webgpu.md) | Accepted (amends [0006](0006-no-runtime-rhi.md), [0212](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)) |
