# Local Development

This page is the contributor loop for the Optics monorepo: rebuild a C change,
run it through the Rust bindings, attach a debugger, iterate on shaders and UI,
and run the fast test layer while working. It assumes the toolchain and
dependencies from [Setup](setup.md).

User-facing instructions for building the examples and interpreting their output
live in [Build and Run from Source](../../how-to/build-and-run.md). The test
architecture and layer contracts live in [Testing](testing.md).

---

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
remove them when the experiment ends:

```bash
rm -rf build-*
```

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
./build/examples/showcase/widget_gallery
```

`meson compile` rebuilds only what changed. A header edit can rebuild much of the
tree; a `.c` edit usually relinks one library and the example that uses it. Do
not rerun `meson setup` for source edits.

Run the smallest binary that exercises the change:

| Change | First program to run |
| :--- | :--- |
| `gfx` canvas, effects, readback | `./build/examples/getting_started/custom_effect /tmp/out.ppm` (headless) |
| `gfx` graphics pipeline, custom SPIR-V, frame target | `./build/examples/getting_started/shader_window` |
| `window` event loop, presentation | `./build/examples/getting_started/canvas_window` |
| `ui` widgets, layout, text | `./build/examples/showcase/widget_gallery` |
| `app` shell, frame cadence | `./build/examples/getting_started/hello_app` |

The startup handshake and expected per-program behaviour are documented in
[Build and Run from Source](../../how-to/build-and-run.md#3-run-the-windowed-programs).

---

## 3. Run Through Cargo

Build the C tree once, then drive the Rust side from the repository root. The
workspace example is `optics-app`'s `hello`:

```bash
cargo run -p optics-app --example hello
```

The Rust side additionally needs Rust 1.85 or newer, `pkg-config`, and
`libclang` for `bindgen`; [Use Optics from a Rust
Project](../../how-to/use-optics-from-rust.md#1-install-the-prerequisites) lists the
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
cargo run -p optics-app --example hello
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
[Build and Run from Source](../../how-to/build-and-run.md#5-validation-layers-and-gpu-selection).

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

```bash
RUST_BACKTRACE=1 cargo run -p optics-app --example hello
rust-gdb --args target/debug/examples/hello
```

The Rust example calls into the same shared libraries, so a C breakpoint works
from the same debugger session. Build the C tree with debug symbols first.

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

For extra passes during a fade, check [animation and layer costs](../internals/animation-and-layers.md).
For browser frame times, see [Profile WASI Canvas](profile-wasi-canvas.md).

Configure with `-Dtracy=true` to compile the Tracy instrumentation into the
libraries, then connect the Tracy GUI to the running program. Without the
option, the telemetry facade compiles to no-ops and adds no link dependency
(ADR-0138).

The [frame pacing probe](../../../tools/probes/frame_pacing.c) runs for
eight seconds in a desktop session and prints one row per second on exit.
Build with `-Dexamples=true` and select the behavior to profile.

```bash
./build/tools/probes/frame_pacing skip
./build/tools/probes/frame_pacing static
```

In `skip` mode the app requests a render skip on three of every four
builds while maintaining display cadence (ADR-0187). Look for build
rates near the display refresh rate. Measure CPU usage with
`/usr/bin/time -v` to detect busy loops.

In `static` mode the probe alternates one second of animation and one
second of static content (ADR-0127). Each static phase schedules a wake
for the next transition. Expect few or no record callbacks during a quiet
static phase. The counters track builds, explicit skip requests and
record callbacks. Use the pacing trace below for presentation evidence.

---

### Capturing frames

On Wayland, set `OPTICS_TRACE_PACE=1` to record frame pacing into bounded
in-memory rings. The backend writes the capture at shutdown to a new
`/tmp/optics-pace-*` file, or to a new path supplied in `OPTICS_TRACE_PACE_FILE`.
The path must not exist. While the window is running, trace recording performs
no file or stderr writes. Each thread retains its newest 16,384 events.
Its header reports the number of overwritten events and the callback watchdog
timeout count over the entire capture, including events that left the ring.

In each `present` record, `host_record_ns` measures elapsed time spent building
the application's display list, including encoder creation and finalization.
It is zero when the host recording path did not run. On the threaded backend the
UI thread passes the measurement with the display list actually presented. On
the single-thread backend this span is included in `record_ns`.
In a Wayland `decision` record, `pending=1 bufferless=1` indicates an
outstanding frame callback from a commit that kept the previous buffer. A
new host redraw can replace that callback. A pending grant attached to a real
paint keeps subsequent frames paced until the callback fires.

Client timestamps (`time_ns`) use `optics_window_now_ns()`. A `present` record
describes the client call returning, and `presented` carries the separate
compositor feedback timestamp and flags. Interpret that timestamp using
`presentation_clock_id` in the header. Join `request` and feedback records
by their Wayland object ID in event order. IDs can be reused after a feedback
object completes. The corresponding pulse token connects that request to the
client callback and present records. Absolute timestamps from `wl_callback.done`
have an unspecified base.

A `decision` record gives the pacer action and the inputs it used, including
the pending grant, application animation request, UI damage, forced paint,
and host skip or static declarations. An `acquire` begins a client frame
attempt. The matching `present` gives the result and elapsed stages.
A callback-only commit can leave the same pixels on screen.

To retain events when the application is interrupted, launch it through
the live collector. The window threads send numbered, nonblocking local
datagrams to the collector. A slow reader can lose samples. Gaps in each
writer's ordinals and the shutdown trace's `live_dropped` count expose this.
The output file must be new. Pass `--duration <seconds>` for bounded long
captures; on `--duration`, `SIGINT`, or `SIGTERM`, the collector terminates the
application gracefully and drains remaining datagrams before exiting. A bounded
`--duration` capture exits `0` once a valid pacing header was received and the
application stops cleanly (including default `SIGTERM` termination), and exits
non-zero if the application crashes, hangs past the shutdown grace period, or
emits no pacing header.

```bash
trace_dir=$(mktemp -d)
OPTICS_TRACE_PACE_FILE="$trace_dir/shutdown.trace" \
  python3 tools/probes/capture_wayland_pace.py "$trace_dir/client.live" -- \
  ./build/examples/showcase/default_theme --pace-label
```

The showcase's `--pace-label` increments a visible label in the fixed sidebar
on every build. Each page change reports its update counter, and orderly exit
reports the total. It stays active when the content pane scrolls or switches
sections.

Analyze a live file or shutdown ring, optionally gzip-compressed, with the
nominal fixed refresh rate. Choose the actual output and workload.

```bash
python3 -B tools/probes/analyze_wayland_pace.py "$trace_dir/client.live" \
  --hz 60 --output physical --workload continuous
meson test -C build wayland_pace_collector_selftest wayland_pace_analyzer
```

The JSON reports nearest-rank percentiles of positive intervals between
successive `presented` timestamps in arrival order. `p999` means P99.9.
Duplicate and backwards timestamps are counted separately. All positive
gaps remain in the distribution, including idle time and occlusion.
Only `continuous` applies the every-refresh thresholds. Use `interaction`
for normal usage and `exercise` for resize, scaling and visibility changes.
A gap over 50 ms needs independent attribution.

Use `--metadata observations.json` for externally recorded
`visible_intervals_s` and `hidden_intervals_s`. Each is a list of
`[start, end]` pairs in absolute client monotonic seconds. The tool
compares those ranges with feedback arrival and watchdog times.
Time to the next feedback after returning measures client receipt.
A trace alone cannot prove visibility. Hardware timing statistics use
adjacent feedback events carrying both HW_CLOCK and HW_COMPLETION.
Record independent display flips when timestamps are estimated.

`--require-eligible` exits 1 for an incomplete or suspect diagnostic.
A physical output, 30 minutes of feedback and a reported visible interval
covering the run are necessary. Use `--output headless` for virtual displays,
including those rendered on a GPU. Inspect per-writer ordinal gaps and
shutdown counters for loss. Live ordinals cannot reveal a missing tail.
A jump in the output refresh sequence can reflect idle display periods.
Even an eligible run leaves the [hardware release checks](release.md#wayland-hardware-qualification)
open, including the diagnostics-off baseline and separate validation run.

Some compositors refuse screen-capture protocols. The Wayland backend can
write what it presents instead:

```bash
OPTICS_WINDOW_CAPTURE=/tmp/frame.ppm OPTICS_WINDOW_CAPTURE_INTERVAL_MS=250 ./your-app
```

Each capture replaces the file atomically (binary PPM, device pixels), at most
once per interval — default 250 ms, floored at 1 ms because every capture waits
for the GPU copy. Unset, the hook is a single cached branch. A frame is dropped
rather than written when the surface resized between arming it and collecting
it, so a capture file never disagrees with its own header. Convert with any
image tool, for example `magick /tmp/frame.ppm frame.png`.

## 5. Hot Reload and the Edit Loop

Optics has no in-process hot reload. Nothing swaps a widget tree, a shader
pipeline, or a shared library under a running process, and application state is not
serialized across launches. The supported loop is **rebuild, relaunch, restore
the state you need**.

| Edit | Rebuild command | Then |
| :--- | :--- | :--- |
| `.c` / `.h` under `libs/` or `examples/` | `meson compile -C build` | Relaunch the binary. |
| `.slang` shader | `meson compile -C build` | Relaunch the binary; Meson compiles to SPIR-V and embeds it via C23 `#embed` (ADR-0156, ADR-0210). |
| Rust binding or example | `cargo run -p optics-app --example hello` | Cargo rebuilds the Rust side. If the C libraries changed too, run the Meson compile first. |
| Build option or dependency | `meson setup --reconfigure build ...` | `meson compile -C build`. |

Because each launch starts from the closure's initial values, keep the state that
matters (selected page, slider positions, loaded document) in a small explicit
struct and seed it from a file or environment variable while iterating. That is
application code, not a framework feature.

When `-Dbuildtype=debug` is set, Meson passes `-g -O0` to `slangc` so captured
frames retain shader source lines. Applications that want hot-reload can load
fresh SPIR-V words from disk, create a new pipeline, publish it, and release
the old one — pipeline release is frame-in-flight safe
(`libs/gfx/tests/vulkan/test_pipeline_swap.c`).

Optional file-watcher automation, if the tool is installed:

```bash
# Recompile C on save; relaunch remains manual.
watchexec -w libs -w examples -- meson compile -C build

# Rust-only edits: rebuild and restart the example.
cargo watch -x 'run -p optics-app --example hello'
```

`cargo watch` does not watch `libs/`; `watchexec` does not restart a windowed
process. Do not run two Meson compiles against `build/` at once — the build
directory serializes access and the second invocation waits or fails.

---

## 6. Unit Tests While Iterating

The fast loop is the `unit` suite: CPU-only, deterministic, and independent of a
Vulkan device or a compositor. Run it after a change, then widen to
`integration`/`e2e` before pushing:

```bash
meson test -C build --suite unit
meson test -C build -v test_zero_alloc     # one test, full output
```

A failing unit test prints `file:line` through `OT_EXPECT`; the matching source
is under `libs/<library>/tests/`. Full logs land in
`build/meson-logs/testlog.txt`.

Rust tests are a separate layer:

```bash
cargo test --workspace
cargo test -p optics-app
cargo test -p optics-gfx --test cpu_canvas
cargo clippy --workspace --all-targets -- -D warnings
```

Run the [full CI formatting check](setup.md#formatting) before submitting changes.

The layer contract, skip semantics, sanitizer setup, and the decision tree for
adding a test are in [Testing](testing.md). Before a release, run the manual
smoke sequence in [Release](release.md#manual-pre-release-smoke-run).

---

## 7. Common Failures

| Symptom | First check |
| :--- | :--- |
| `pkg-config failed for optics-gfx` in a Cargo build | `build/meson-uninstalled/optics-gfx-uninstalled.pc` exists; run `meson setup build -Dtests=false && meson compile -C build`. |
| The same error although `pkg-config --modversion optics-gfx` works | The C tree and crate versions differ; the probe requires an exact match. |
| `cannot open shared object file` when a Rust example starts | The link is shared and the loader cannot see the build tree. Keep `build/` discoverable, use the emitted rpaths, or set `OPTICS_STATIC=1`. |
| A C change does not appear in a Cargo run | Rebuild the selected development tree with `meson compile -C build` and check `OPTICS_BUILD_DIR`. |
| `validation=off` in a debug run | The validation layer is not installed or not enumerated by the loader. |
| A windowed run fails before `device created` | Loader, driver, or compositor setup — not widget code. |
| A window is blank after `first frame presented` | The `record` / `build` callback drew nothing or drew outside the damage set. |

---

## See Also

- [Setup](setup.md) — dependencies, build options, and editor integration.
- [Testing](testing.md) — layer contracts, test selection, and sanitizers.
- [Build and Run from Source](../../how-to/build-and-run.md) — the public build, run, and output runbook.
- [Cross-platform](../cross-platform.md) — backend-specific requirements and verification.
- [Release](release.md) — release gates and the manual smoke sequence.
