# Optics developer tools

[Configure Meson](../docs/dev/guides/setup.md#configure) with `-Dtests=true`
and Python 3.11 or later. Run the default tests or select a smaller set.

```sh
meson test -C build
meson test -C build --suite lint --suite tooling --print-errorlogs
meson test -C build canvas_consistency
meson test -C build leak_coverage resource_leak
```

The [owning module](../docs/dev/guides/testing.md#topology-and-registration)
declares its tests and dependencies. Meson supplies the host shader target.
For an explicit check of SPIR-V, DXIL and MSL together, run
`python3 libs/gfx/shaders.py check --target all`. See
[formatting](../docs/dev/guides/setup.md#formatting) for the CI formatting command.

## Regenerate tracked files

| Change | Command |
|---|---|
| ADR metadata or new decision | `python3 tools/check_adrs.py --write` |
| Public declaration or its documentation | `python3 tools/gen_symbols.py` |
## Responsibilities

- [`prepare-source.py`](prepare-source.py) stages a verified
  [Cargo directory source](../docs/how-to/use-release-archive.md#prepare-a-locked-rust-application)
  for applications building without Slang.
- `check_adrs.py` and `gen_symbols.py` maintain generated documentation.
  The [link tests](../tests/project/test_doc_links.py) run through Meson.
- `check_library_purity.py` enforces boundaries across libraries.
  `c_source.py` provides shared C source inspection helpers.
- `android/` provides the NDK cross file and verifies private release evidence. Portico owns device applications.
- `config/` holds sanitizer and Vulkan validation settings.
- `ci/` provisions test environments and verifies packages and release archives.
  The [workflow fixtures](../tests/project/test_release.py) run without credentials.
- `wasm/` builds the [WASI SDK](../docs/how-to/render-in-browser.md) for
  C and Rust. The [consumer test](../libs/gfx/tests/wasm/run.sh) checks the
  installed CPU or WebGPU backend.
