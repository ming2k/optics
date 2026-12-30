# Agent Directives

## 1. Operational Guardrails (Hard Constraints)
- **Prohibited Git Commands**: NEVER execute `git stash`, `git branch`, or `git reset`.
- **Command Termination**: All commands MUST be finite and self-terminating. Never start background servers or unbounded loops without a strict timeout.
- **Clean Git State**: Do not leave scratch files, temporary binaries, or untracked test logs in the working tree.
- **macOS CI** stays disabled by default. Obtain explicit permission from the repository owner before restoring, enabling, dispatching or retrying any macOS CI job. A general request to push or run CI does not grant this permission.

## 2. Core Mental Model & Subsystem Boundaries
- **Topology**: Optics provides graphics infrastructure for interactive software. Its two C23 libraries use `<optics/...>` and `optics_<mod>_` (ADR-0235). Native windows, events, services, UI and application hosting belong to the separate Portico project. Only its optional graphics packages use Optics. Keep Optics independent of Portico.
  - `gfx` (`liboptics_gfx`, compile-time native GPU backend per OS — Linux: Vulkan 1.3+, Windows: Direct3D 12, macOS: Metal 4, ADR-0212): RHI, 2D vector canvas (GPU & CPU backend `<optics/gfx/canvas_cpu.h>`), compute pipelines, image effects, analytic curve kernel, analytic SDF, color management. One library, one ABI, no optional modules. Libraries above `gfx` must never include graphics-API headers (`<vulkan/vulkan.h>`, `<optics/gfx/vulkan.h>`, `<d3d12.h>`, `<Metal/Metal.h>`).
  - `text` (`liboptics_text`, → gfx): HarfBuzz-backed text shaping, layout metrics, and dynamic texture atlas caching.
- **Pure C23 Baseline**: Idiomatic modern C (`-std=c23`) across all modules:
  - Pointers: Always use `nullptr` (never `NULL` or `0`).
  - Zero-initialization: Always use `{}` (never `{0}`).
  - Enums: Explicit underlying types (`typedef enum name : uint32_t { ... }`).
  - Attributes: Standard C23 `[[nodiscard]]`, `[[reproducible]]`, `[[unsequenced]]`.
  - Assertions: Standard C23 `static_assert(cond, msg)`.
- **Descriptor Rule (ADR-0166)**: Public functions take at most four parameters and group extra configuration into a single typed descriptor (`const optics_<mod>_<item>_opts *` or `_desc *`). Scalar setters and getters stay positional. Pure math and geometry kernels keep positional operands and are exempt from the parameter limit. Express variants through descriptor fields. Do not use variant suffixes (`_ex`, `_wrapped`, `_primary`).
- **Semantic Naming & Namespace (ADR-0170)**: Every library uses its canonical semantic name under `libs/<mod>/`, installs headers under `include/optics/`, prefixes public C symbols with `optics_<mod>_`, and publishes `optics-<mod>` crates.
- **Core Purity Boundary (ADR-0174)**: Core libraries must NEVER embed external asset/document format parsers (SVG, PNG, JPEG, glTF, JSON) or branded OS materials (`optics_material_`, `liquid_glass`, `mica`, `acrylic`). Review dependencies and embedded parsers. `tools/check_library_purity.py` checks branded identifiers, retired directories and header boundaries.
- **Library Stdout Purity**: Shared library TUs must never write to `stdout` (`printf`, `puts`), reserving stdout for IPC. Use `stderr` for diagnostics.

## 3. Engineering Discipline
- **Mechanisms Over Exhortations**: Rely on C23 compiler attributes (`[[nodiscard]]`, `static_assert`), link-time library separation, and automated tests to guarantee invariants. Never rely on natural-language comments alone.
- **Anti-Inflation**: Do not mint pseudo-invariant tags. Model states via typed enums, and layout metrics via design constants ([enforced invariants](docs/dev/standards/architecture.md#enforced-invariants)).
- **Verification**: Run `meson test -C build` and the [CI formatting check](docs/dev/guides/setup.md#formatting) before declaring tasks complete. Check new untracked sources explicitly.
- **Clean Epistemic Lineage**: References must resolve to canonical in-repo ADRs (`docs/adr/0001`+).

## 4. Project rules and procedures

Start with [project governance](docs/governance.md#responsibilities).
Follow the relevant decisions, standards and procedures before changing
a contract or documentation.
