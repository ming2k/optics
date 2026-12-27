# Optics Developer Tooling

Use Python 3.11 or later for the test suite. The checks use the standard library.

---

## 1. Developer Workflows

### Code Formatting
See [Formatting](../docs/dev/guides/setup.md#formatting) for editor setup,
Meson targets and the full CI check.

### Running Tests & Lint Checks
```bash
meson test -C build --suite unit          # CPU-only unit layer
meson test -C build --suite integration   # Vulkan / font / cross-library seams
meson test -C build --suite e2e           # public-API end-to-end scenarios
meson test -C build --suite tooling       # SPIR-V validation & tooling checks
meson test -C build --suite lint          # essential tree-level checks
```

### Tree-Level Checks
Run from the repository root. For checks that use `build/`, configure with
`-Dtests=true` and run `meson compile -C build` first.

```bash
python3 tools/check_versions.py           # Meson / C headers / Cargo version lockstep
python3 tools/check_adrs.py               # ADR metadata, relationships and generated register
python3 tools/check_doc_links.py          # local links, entry points, headings and public audience boundary
python3 tools/check_listeners.py          # Wayland listener-slot safety (ADR-0145)
python3 tools/check_library_purity.py     # no stdout in libs, core purity & GPU-API boundary (ADR-0174/ADR-0212)
python3 tools/check_shader_targets.py     # local platform shader checks (ADR-0212)
python3 tools/check_shader_targets.py --target all  # explicit SPIR-V, DXIL and MSL checks
python3 tools/check_canvas_parity.py      # GPU vs CPU canvas pipeline oracle parity
python3 tools/check_gpu_object_ledger.py  # Vulkan object observation ledger coverage
python3 tools/check_leaks.py --build-dir build  # registered leak tests and compiled attribution
meson test -C build header_install_plan         # public header sources and destinations
python3 tools/gen_symbols.py --check      # docs/reference/symbols.md matches public headers
```

Regenerate the [ADR register](../docs/adr/index.md) after adding a
decision or changing its metadata.

```bash
python3 tools/check_adrs.py --write
```

Regenerate `docs/reference/symbols.md` after changing a public declaration:
```bash
python3 tools/gen_symbols.py
```

Regenerate the pinned Wayland listener contract after upgrading `wayland-protocols`:
```bash
python3 tools/check_listeners.py --fix
```

## 2. Responsibilities

- `c_source.py` masks comments and literals and locates ordinary function
  bodies for source checks. Keep policy in the individual checkers.
- `meson_info.py` reads Meson's configured build metadata. Use the active
  test commands, executable sources and install plan for build checks.
- `config/` holds reviewed contracts, exemptions and diagnostic settings.
- `ci/` exercises installed packages, shader archives and native test environments.
- `probes/` captures and analyzes [Wayland pacing](../docs/dev/guides/testing.md).
- `wasm/` builds and tests the [WASI SDK](../docs/how-to/render-in-browser.md).

See [Testing](../docs/dev/guides/testing.md) for the scope of each check.
