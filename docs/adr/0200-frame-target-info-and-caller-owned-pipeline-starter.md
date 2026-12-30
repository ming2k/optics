---
id: ADR-0200
title: "The recording frame describes its own target: extent and container are facts of the frame, not constants of the host"
status: accepted
date: 2026-12-05
scope: [gfx, crates/optics-gfx, examples, tests, docs]
superseded_by: null
negative_knowledge: true
---

# ADR-0200: The recording frame describes its own target

- Status: Accepted
- Date: 2026-12-05
- Deciders: Optics Architecture Working Group
- Consulted: `libs/gfx` (frame, surface, graphics pipeline, canvas), `libs/window`
  (frame loop, `prepare` seam), `crates/optics-gfx`
- Informed: Core Engineering
- Depends on: [ADR-0149](0149-damage-scoped-windowed-frames.md),
  [ADR-0187](0187-presentation-timing-pulse-contract.md),
  [ADR-0197](0197-shader-support-three-layer-contract-and-offline-compiler.md),
  [ADR-0199](0199-shader-contract-completion-vertex-output-and-layout-ties.md)

---

## Context and Problem Statement

A caller that writes its own shader — the supported way to learn or ship a
graphics technique on this stack — needs two facts to build a
`optics_gfx_graphics_pipeline` and record into a frame:

1. the pixel **format** of the target, because
   `optics_gfx_graphics_pipeline_desc.color_format` is required and a mismatch
   with the pass attachment is a Vulkan error whose only symptom is a black
   frame;
2. the target's **device-pixel extent**, because a viewport and scissor are
   expressed in device pixels while every host-facing size (`optics_window_get_geometry`,
   `optics_app_get_geometry`) is logical.

Neither was reachable from the object that owns the recording. `optics_gfx_frame`
is opaque and had no target accessor; `optics_gfx_surface_vk_format` and
`optics_gfx_surface_get_info` exist, but `window` and `app` never hand a surface
to the host — `optics_window_ui_start_info` carries a device, a scale and a colour
scheme, and nothing else. The only correct value was therefore *known by gfx and
withheld from the caller*.

The concrete consequence is measurable. The first windowed fragment-shader
program written against this tree hard-codes `OPTICS_GFX_FORMAT_BGRA8_UNORM`
because that is what one compositor negotiated; on an RGB10A2 or RGBA16F surface
the same program draws nothing. The same program computed its viewport from
`optics_window_get_geometry`, which is correct only at scale 1.0 and produced a
quarter-filled window on the 2× display used to develop it. Neither mistake is
visible to the compiler, to `optics-sc`, or to any existing test.

A second asymmetry made the defect explicit: the Rust binding was already
correct by accident. `optics_gfx::Frame` carries `&Surface`, so
`Frame::surface_size()` and `Frame::begin_render_pass()` derive the format from
the surface. The C API, which the Rust type wraps, could not. One binding could
express what the other could not, which is a seam defect rather than a missing
convenience.

### Why not the three obvious alternatives

- **Hand the host the `optics_gfx_surface`.** `window` owns the surface. Making
  it public on the start-info struct widens the `window` contract for one gfx
  query, gives the host a handle whose lifetime it does not control, and invites
  exactly the resize races the frame loop exists to hide.
- **Record the format in the pipeline and let Vulkan check it.** Vulkan does not
  check it. A single-sample render pass accepts a pipeline whose format differs
  from the attachment's; the driver writes through the attachment's format and
  the mismatch is silent. Verified: swapping BGRA8→RGBA8 in the pipeline of the
  new test left every pixel assertion green. A format that is silently ignored
  cannot be a correctness mechanism.
- **Add two positional accessors (`..._width`, `..._format`).** Two calls can
  straddle a resize and return a viewport that disagrees with its attachment
  format. The pair is one coherent answer, so it is one struct.

---

## Decision Drivers

1. **The owner of a fact is the recorder.** gfx knows the format and extent at
   `begin_frame`; the API must let the recording context state them.
2. **No new edge in the library graph.** The fix must not make `window` export
   gfx resources.
3. **One answer, one snapshot.** Extent and format are consumed together
   (viewport + pipeline); returning them separately invites a resize race.
4. **Symmetry with the Rust binding.** The C API and `optics-gfx` must express
   the same capability, or the binding has to invent it.
5. **The claim must be checkable.** "The reported format is the rendered
   format" is only meaningful if a test fails when it is not.

---

## Architectural Decisions

### 1. `optics_gfx_frame_get_target_info` is the single accessor

```c
typedef struct optics_gfx_frame_target_info {
    uint32_t width;  /* device pixels */
    uint32_t height; /* device pixels */
    optics_gfx_format format;
} optics_gfx_frame_target_info;

OPTICS_GFX_API void optics_gfx_frame_get_target_info(const optics_gfx_frame *f,
                                                     optics_gfx_frame_target_info *out);
```

- It lives in `<optics/gfx/core.h>` beside `optics_gfx_frame_device`: same
  ownership (a borrowed fact of the recording context), same header, no new
  dependency.
- It returns the extent of the surface's images (`s->extent`), not the logical
  window size. Those are the pixels a viewport is expressed in.
- A NULL or not-yet-begun frame yields a zeroed struct; a NULL `out` is a no-op.
  No error result, because every frame has a target and "not begun" has a
  truthful zero.
- Nothing else rides along. `present_mode` was considered and left out: no
  pipeline state depends on it, and a host that wants it already has
  `optics_gfx_surface_get_info` wherever it holds the surface.

### 2. `window` and `app` do not change

The `window` → `gfx` edge is unchanged, `optics_window_ui_start_info` is
unchanged, and no host ever holds a surface. A host that needs the target reads
it from the `optics_gfx_frame *` it was already given in `prepare`. This is the
smallest possible contract: one gfx function, zero new cross-library surface.

### 3. The Rust binding mirrors it

`optics_gfx::Frame::target_info()` wraps the C accessor and returns a
`TargetInfo { width, height, format }`. There are no `target_format()` /
`target_size()` shorthands: each would be a separate C call, which is exactly
the resize straddle decision 1 rules out. `surface_size()` and
`surface.format()` stay — they answer "what is the surface", which is a
different question from "what is this frame recording into" when a resize is in
flight.

### 4. The starter that proves the seam is the missing one

`examples/getting_started/shader_window.c` is the first example whose pipeline is
caller-owned and whose target format comes from the frame. It sits between
`canvas_window` (vectors, fixed pipeline) and `custom_effect` (compute, headless):
a full-screen fragment shader with `resolution`, `aspect`, `time` and `pointer`
in its push block, drawn by `prepare` into the frame's default attachment with
`no_clear` set. `time` is elapsed `optics_window_now_ns` — the clock the frame
loop paces against (ADR-0187) — not a frame count times 1/60, so the shader
runs at the same speed at any refresh rate.

Its shader pair is the contract's teaching surface, so the two stages are
deliberately asymmetric: the fragment stage owns the push block (`optics-sc`
emits `shader_window_frag_push` plus per-field `static_assert`s), and the vertex
stage is compiled with `--no-push-struct` so it contributes only `_PUSH_BYTES`.
The C file asserts the two extents agree — the one rule a graphics pipeline
imposes and the only thing that can make a two-stage pair a black frame.

### 5. The claim is enforced by two tests with different evidence

- `tests/gfx/integration/test_frame_target_info.c` pins the accessor to an
  **independent ground truth**: it creates the offscreen surface with an explicit
  `offscreen_format_desc` of RGBA8, so the assertion `info.format == RGBA8_UNORM`
  cannot be satisfied by a hard-coded constant in the accessor. It also draws a
  triangle into the frame's default attachment using the reported format and
  asserts the readback, which proves the reporting path and the render path
  agree end to end.
- `tests/gfx/integration/test_shader_window_pixels.c` runs the starter's own two
  shader artifacts headless and asserts that the image is non-constant, non-black,
  and that **both `time` and `pointer` change the readback**. That last pair is
  the assertion a mis-sized or unbound push block fails; it was verified by
  removing `pc.time` from the shader and watching the test go red.

Both live in `integration` because they need a Vulkan device. Neither is
`unit` (a device boundary is crossed) nor `e2e` (they assert a shader's pixels,
not a public composition).

### 6. Negative knowledge earned while implementing

- **A single-sample pass does not validate the pipeline's colour format.**
  Plumbing a deliberately wrong format through the whole render path left the
  pixel assertions green on the development driver. A test that asserts "it
  rendered" therefore does **not** pin the format; the ground-truth construction
  in decision 5 is what does.
- **`optics_gfx_frame_abandon` accepts only a SUBMITTED frame.** A frame that was
  begun and never submitted cannot be abandoned, and the surface slot stays
  occupied, so the next `begin_frame` returns `OPTICS_GFX_ERROR_INVALID_STATE`.
  A test that probes a frame must submit-and-present it (or record into it),
  never "begin, read, discard".
- **The generated push struct is named per stage.** `shader_window_push` does not
  exist when two stages both emit structs; the names are
  `shader_window_vert_push` and `shader_window_frag_push`. One stage must own the
  layout (`--no-push-struct` on the other), or the example has two structs to keep
  in sync for one layout.
- **`prepare` is enough to sustain animation.** A host with only `prepare` and
  `optics_window_request_animation_frame()` keeps ~60 Hz; the decoupled presenter
  thread is not required. `no_clear` is required, or the canvas pass that follows
  clears what `prepare` drew.

---

## Consequences

### Positive

- A caller-owned pipeline can be written against the negotiated target with no
  hard-coded format and no logical/device pixel confusion.
- `window` and `app` gain nothing to own, test, or keep stable; the fix is one
  gfx accessor in the header that already lists frame queries.
- The C API and the Rust binding now express the same capability, so the binding
  no longer has to derive by accident what the C API withheld.
- The tree gains the missing starter shape: "edit a fragment shader, see it in a
  window", with the push block reflected and asserted rather than transcribed.

### Negative & Trade-offs

- One more public symbol and one more struct in `core.h`.
- `test_shader_window_pixels` compiles the example's shaders a second time
  (once for the example target, once for the test) because the integration suite
  must run with `-Dexamples=false`. The cost is two `slangc` invocations; the
  alternative — a test that silently skips when examples are disabled — trades a
  real assertion for a green line.
- The accessor reports the surface's extent, so a host that renders into a
  caller-owned image still reads that image's extent from the image. That is
  correct (the image owns it) but means the accessor is deliberately not "the
  target of any pass"; it is the frame's default target.

---

## Rejected Alternatives & Negative Knowledge

### 1. Publish the surface on `optics_window_ui_start_info`
- **Why considered**: One field, and every gfx surface query becomes reachable.
- **Why rejected**: Widens `window`'s contract for one gfx query and hands out a
  handle the host does not own, whose validity changes under a resize the frame
  loop is meant to hide. It also breaks the property that `window` owns the
  surface and the host owns only callbacks.

### 2. Let Vulkan reject a format mismatch
- **Why considered**: It would need no API at all.
- **Why rejected**: Measured. A single-sample pass accepts a mismatched pipeline
  format and renders; the pixel assertions stayed green. A silent mismatch cannot
  be the gate.

### 3. Two positional getters
- **Why considered**: `optics_gfx_frame_width(f)` reads naturally beside
  `optics_gfx_frame_index(f)`.
- **Why rejected**: Extent and format are consumed together. Two calls can
  straddle a resize and produce a viewport that disagrees with the attachment
  format; one struct is one snapshot.

### 4. Put the starter's shader under `tests/` only
- **Why considered**: Keeps examples and tests from duplicating a compile.
- **Why rejected**: The starter is the documentation. A shader that lives only
  under `tests/` is not something a reader can edit and run; the example must own
  it, and the test reuses the same source.

---

## Links

- Related Standards: [Architecture](../dev/standards/architecture.md),
  [API design](../dev/standards/api-design.md), [Testing](../dev/guides/testing.md)
- Amends: none (extends [ADR-0149](0149-damage-scoped-windowed-frames.md)'s
  frame model with one accessor)
- Guide: [Write a custom image effect](../how-to/write-a-custom-effect.md)
- Starter: [`examples/getting_started/shader_window.c`](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/examples/getting_started/shader_window.c)
- ADR Index: [ADR Index](index.md)
