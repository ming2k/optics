# Local Development

This page is the contributor loop for the Optics workspace: rebuild a C change,
run it through the Rust bindings, attach a debugger, iterate on shaders and text,
and run the fast test layer while working. It assumes the toolchain and
dependencies from [Setup](setup.md).

User-facing instructions for building the examples and interpreting their output
live in [Build and Run from Source](../../how-to/build-and-run.md). The test
architecture and layer contracts live in [Testing](testing.md).

---

## Test with a downstream worktree

Run `git worktree list` in each repository before creating a checkout.
A workspace path may be a symlink to the primary Optics checkout. Check
`pwd -P` and `git branch --show-current` before editing it.

Build Optics once per source tree. In the consumer's linked worktree,
point both the Rust bindings and native library paths at that same build.
Keep path overrides in the consumer's ignored Cargo configuration.
Use separate build directories for release checks. Before promoting a
change, verify the consumer on its pinned dependencies and review
`git diff --cached` for local paths and lockfile changes.

## 1. One Build Tree, One Source of Truth

The Meson tree is the authority for every C library, example, and test.
For a fresh tree, [select a toolchain](setup.md#configure) first. We
recommend Clang. Continue using your configured tree for incremental builds.

```bash
meson compile -C build
```

`build/` is the canonical local development directory. The Rust crates under
`crates/` discover it through `optics-build`, so the C tree does not need to be
installed for `cargo` to work. Keep matrix and sanitizer trees separate
(`build-release`, `build-asan`, `build-vk`, …), treat them as disposable, and
remove the specific directories once the experiment ends.

Reconfigure only when an option or a dependency changed:

```bash
meson setup --reconfigure build -Dexamples=true -Dtests=true
```

For the option matrix, build-directory conventions, and editor setup, see
[Setup](setup.md). `build/compile_commands.json` is what `clangd` needs; symlink
it into the repository root if the root path is unused.

---

## 2. The Daily C Loop

A C change is one incremental compile plus a relaunch:

```bash
meson compile -C build
meson test -C build canvas_cpu canvas_damage_replay
```

`meson compile` rebuilds only what changed. A header edit can rebuild much of the
tree; a `.c` edit usually relinks one library and the example that uses it. Do
not rerun `meson setup` for source edits.

Run the smallest binary that exercises the change:

| Change | First program to run |
| :--- | :--- |
| `gfx` canvas, effects, readback | `./build/examples/getting_started/custom_effect /tmp/out.ppm` (headless) |
| Graphics pipelines or custom shaders | `meson test -C build graphics_pipeline canvas_render` on Vulkan |
| Canvas CPU rasterization | `meson test -C build canvas_cpu canvas_paint` |
| Text shaping or caret metrics | `meson test -C build text_caret text_paragraph_cache` |
| Shared and static package versions | `meson test -C build version_lockstep version_lockstep_static` in a dual build |

## 3. Run Through Cargo

Build the C tree once, then test the Rust bindings from the repository root.

```bash
cargo test --locked -p optics-gfx --test cpu_canvas
```

The Rust side additionally needs Rust 1.85 or newer, `pkg-config`, and
`libclang` for `bindgen`; [Use Optics from a Rust
Project](../../how-to/use-optics-from-rust.md) lists the
full set.

`optics-build` finds the checkout, prepends `build/meson-uninstalled/` to
`PKG_CONFIG_PATH`, and relays rpaths for the shared libraries, so no
`LD_LIBRARY_PATH` is needed on Linux and the DLLs are staged on Windows. The
probe requires the C build and crate versions to match exactly.

Useful overrides:

| Variable | Effect |
| :--- | :--- |
| `OPTICS_BUILD_DIR=/path/to/build` | Require this tree to supply each requested uninstalled package. |
| `OPTICS_SOURCE_DIR=/path/to/checkout` | Point `bindgen` at headers from a different checkout. |
| `OPTICS_STATIC=1` / `OPTICS_DYNAMIC=1` | Force one link mode for every Optics module in the build. |

When developing against an existing Meson tree, rebuild it after C edits.

```bash
meson compile -C build
cargo test --locked -p optics-gfx --test cpu_canvas
```

Shared libraries reload at process start. With `OPTICS_STATIC=1` or the
`static` feature, relink the binary after changing an archive.

When no build is pinned, the default tree lacks the requested package and
pkg-config finds no exact installed match, `optics-build` can configure a
separate Meson tree in the user cache. Cargo watches checkout sources and
reruns incremental compilation for that tree. Use `OPTICS_NO_AUTO_BUILD=1`
to disable this fallback or `OPTICS_USE_INSTALLED=1` for installed packages.
External Rust projects follow the same rules plus the
loader setup in [Use Optics from a Rust Project](../../how-to/use-optics-from-rust.md).

---

## 4. Debugging

### Debug symbols and validation

The default Meson buildtype is `debug`, so examples carry symbols and
`OPTICS_GFX_VALIDATION_AUTO` resolves to on. Use `debugoptimized` when the
problem needs optimizer-sensitive code but still wants symbols and validation:

```bash
meson setup build-vk --buildtype=debugoptimized -Dexamples=true
meson compile -C build-vk
```

Confirm the effective layer state from the startup line
(`validation=on`); `--buildtype=release` defines `NDEBUG`, which resolves `AUTO`
to off. Validation and GPU-selection variables are listed in
[Build and Run from Source](../../how-to/build-and-run.md).

### C with gdb or lldb

```bash
gdb --args ./build/examples/getting_started/custom_effect /tmp/out.ppm
# or
lldb -- ./build/examples/getting_started/custom_effect /tmp/out.ppm
```

Set breakpoints on the public function named in the failure, then step inward.
`optics_gfx_get_last_error` returns the message attached to the last failing
`gfx` call; read it before unwinding past the call site. For a crash without a
debugger, enable core dumps in the shell rather than adding print statements to
shared libraries.

### Rust with rust-gdb

Use Cargo's executable path for the current target directory and profile.

```bash
test_bin=$(cargo test --locked -p optics-gfx --test cpu_canvas --no-run --message-format=json |
  jq -r 'select(.target.name == "cpu_canvas" and .executable != null) | .executable')
rust-gdb --args "$test_bin" cpu_canvas_renders_and_reads_back --exact
```

Use debug builds of both libraries for breakpoints across the FFI boundary.

### Sanitizers

Use a dedicated tree; the flags must not leak into `build/`:

```bash
meson setup build-asan -Dtests=true -Dexamples=true \
  -Db_sanitize=address,undefined -Db_lundef=false
meson compile -C build-asan
meson test -C build-asan
```

Meson activates the `sanitizer` test setup automatically, including the
`tools/config/lsan.supp` suppression file. To run an example under the
sanitizers, launch it from `build-asan` the same way as from `build/`. Details
are in [Testing](testing.md#sanitizers).

### Profiling

For browser frame times, see [Profile WASI Canvas](profile-wasi-canvas.md).

Configure with `-Dtracy=true` to compile the Tracy instrumentation into the
libraries, then connect the Tracy GUI to the running program. Without the
option, the telemetry facade compiles to no-ops and adds no link dependency
(ADR-0138).

List the configured microbenchmarks with `meson test -C build --suite bench --list`.
Compare the same executable in release builds on an idle machine. See
[Compare performance baselines](testing.md#compare-performance-baselines).

### Capturing frames

For deterministic output, render to an offscreen surface and read back the
pixels. Follow [Render offscreen](../../how-to/render-offscreen.md) for the
API sequence. On Linux the custom effect example writes a PPM without
opening a window.

## 5. Hot Reload and the Edit Loop

Shader recipes embed compiled outputs into the C library. Run `meson compile
-C build` and restart the consuming process after changing a shader. A static
consumer must relink before it sees the new implementation.

## 6. Unit Tests While Iterating

```bash
meson test -C build --suite unit
meson test -C build canvas_cpu --print-errorlogs
cargo test --locked -p optics-gfx --test cpu_canvas
cargo clippy --workspace --all-targets --locked -- -D warnings
```

Run the [CI formatting check](setup.md#formatting) and `meson test -C build`
before submitting changes.

## 7. Common Failures

| Symptom | First check |
| :--- | :--- |
| `pkg-config failed for optics-gfx` in a Cargo build | `build/meson-uninstalled/optics-gfx-uninstalled.pc` exists; run `meson setup build -Dtests=false && meson compile -C build`. |
| The same error although `pkg-config --modversion optics-gfx` works | The C tree and crate versions differ; the probe requires an exact match. |
| `cannot open shared object file` when a Rust example starts | The link is shared and the loader cannot see the build tree. Keep `build/` discoverable, use the emitted rpaths, or set `OPTICS_STATIC=1`. |
| A C change does not appear in a Cargo run | Rebuild the selected development tree with `meson compile -C build` and check `OPTICS_BUILD_DIR`. |
| `validation=off` in a debug run | The validation layer is not installed or not enumerated by the loader. |
| A GPU integration test skips | Check device selection and validation availability in `build/meson-logs/testlog.txt`. |

## See Also

- [Setup](setup.md) — dependencies, build options, and editor integration.
- [Testing](testing.md) — layer contracts, test selection, and sanitizers.
- [Build and Run from Source](../../how-to/build-and-run.md) — the public build, run, and output runbook.
- [Cross-platform](../cross-platform.md) — backend-specific requirements and verification.
- [Release](release.md) — release gates and the manual smoke sequence.
