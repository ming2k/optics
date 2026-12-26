# Optics Developer Tooling

The `tools/` directory keeps only essential developer scripts, CI helpers, and toolchain configurations.

---

## 1. Developer Workflows

### Code Formatting
Format all C sources in-place using `clang-format`:
```bash
./tools/format.sh          # format in place
./tools/format.sh --check  # check without modifying
```

### Running Tests & Lint Checks
```bash
meson test -C build --suite unit          # CPU-only unit layer
meson test -C build --suite integration   # Vulkan / font / cross-library seams
meson test -C build --suite e2e           # public-API end-to-end scenarios
meson test -C build --suite tooling       # SPIR-V validation & tooling checks
meson test -C build --suite lint          # essential tree-level checks
```

### Tree-Level Checks
Registered in the Meson `lint` suite and runnable directly:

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
python3 tools/check_leaks.py              # leak-test lane coverage against leak-lanes.toml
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

---

## 2. Directory Structure

```text
tools/
├── format.sh                      # clang-format over C sources
├── check_versions.py              # Meson / C / Cargo version lockstep
├── check_adrs.py                  # validates ADRs and derives the register
├── check_doc_links.py             # offline Markdown reference checks
├── check_listeners.py             # Wayland listener-slot safety check (ADR-0145)
├── check_library_purity.py        # stdout purity + core purity boundary (ADR-0174/ADR-0212)
├── check_shader_targets.py        # Cross-native Slang shader gate (SPIR-V/DXIL/MSL, ADR-0212)
├── check_canvas_parity.py         # GPU vs CPU canvas pipeline parity check
├── check_gpu_object_ledger.py     # Vulkan object ledger coverage check
├── check_leaks.py                 # leak-test coverage gate
├── gen_symbols.py                 # generates docs/reference/symbols.md
├── README.md                      # Tooling documentation
│
├── ci/                            # CI helpers
│   ├── check-installed-prefix.sh  # Linux staged install, version and consumer checks
│   ├── check-metal-release.sh     # Historical Metal run verifier (inactive)
│   ├── check-metal-tests.py       # Check Metal test results
│   ├── find-lavapipe-icd.sh       # Locates Lavapipe ICD JSON for headless CI
│   ├── run-conformance-sway.sh    # Runs windowed conformance suite under headless Sway
│   └── run-wayland-soak.py        # Records bounded headless Wayland workloads for CI
├── probes/                        # Frame-pacing probes & Wayland pace capture (built with -Dexamples=true)
│   ├── capture_wayland_pace.py    # Captures live Wayland pacing traces
│   ├── analyze_wayland_pace.py    # Reports frame intervals and stalls
│   ├── test_analyze_wayland_pace.py # Offline pacing fixtures
│   ├── frame_skip_demo.c          # Frame-skipping probe
│   └── paint_static_demo.c        # Static-damage paint probe
│
└── config/                        # Toolchain configuration
    ├── leak-exempt.toml           # Documented leak-gate exemptions
    ├── leak-lanes.toml            # Leak-checked test lanes
    ├── lsan.supp                  # LeakSanitizer suppression list (fontconfig cache)
    ├── vk_layer_settings.txt      # Vulkan synchronization validation
    └── wayland-listeners.toml     # Pinned Wayland event contract (ADR-0145)
```
