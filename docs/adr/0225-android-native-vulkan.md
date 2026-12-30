---
id: ADR-0225
title: "Android NativeActivity and Vulkan presentation"
status: draft
date: 2026-12-28
scope: [gfx, window, app, text, ui, build-system, tests, ci]
amends: [ADR-0212, ADR-0124]
superseded_by: null
negative_knowledge: false
---

# 0225. Android NativeActivity and Vulkan presentation

- Status: Draft
- Date: 2026-12-28
- Decider: Pending
- Decision record: Pending maintainer review

## Context and problem statement

An Android activity can lose its window while its process, device and scene
remain alive. A pause does not establish that the window has been destroyed.
A rotation can preserve both the handle and pixel extent. Detachment must
synchronize with all rendering before the native window callback returns.
A graphics-only client also needs to present without the application shell.

## Decision

1. Extend [ADR-0212 §§1–2](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md#architectural-decisions)
   with Android Vulkan. Target arm64-v8a and API 33 or higher for the direct
   Vulkan 1.3 loader imports. Keep the device checks in
   [ADR-0219](0219-vulkan-device-qualification.md#decision). Make dma-buf a
   Linux capability independent of Vulkan. Use the same SPIR-V programs
   and shader ABI on both platforms. Require an NDK with C23 `#embed`
   ([ADR-0173](0173-retire-vault-and-compat-scaffolding-strokes-as-contours.md#decision)).
   The cross file probes the compiler and falls back to side-by-side r29.
2. The embedder owns the Activity and calls the window binding on the
   NDK glue thread. Window owns the event loop, density, input, display
   pacing and window lifetime. Adapt the thread roles in
   [ADR-0124 §1](0124-dual-thread-ui-and-presentation-pipeline.md#1-concurrency-contract--ownership-separation)
   to that looper. Between generations the event thread owns configuration
   and teardown. During presentation the worker consumes immutable packets
   through the existing mailbox. Keep synchronous presentation for callbacks
   that must share a frame on the event thread.
3. gfx owns WSI. Borrow an ANativeWindow through the native descriptor.
   Retain the device and host across window loss. Stop publishing, join
   the worker, retire outstanding GPU work and release the canvas and
   surface before acknowledging destruction. A new window gets a new
   surface and canvas. Process death still requires normal initialization.
4. Treat a suboptimal frame as successful. Recheck extent and transform
   at the presentation boundary. A stale configuration requires resizing
   the swapchain. Actual native surface loss requires replacement. Keep
   device loss distinct. Preserve the buffer extent and rotation in the
   surface report. Canvas pre-rotates window draws. Custom Vulkan draws
   and damage declarations use physical buffer coordinates. Input and UI
   layout remain in upright logical units.
5. The glue sends contacts through the existing event seam. Map the
   primary touch to a logical pointer for existing widgets. Cancel held and
   queued input on focus loss. Use KeyCharacterMap for physical keys.
   Gate clipboard reads on a focused user gesture and a host request.
   With the full UI, a Java NativeActivity subclass owns the framework
   View, insets, InputConnection and AccessibilityNodeProvider. Java owns
   UTF-16 edits and composition on the main thread. Ordered UTF-8 edits
   cross the wake queue to the glue looper. Tag them with a connection
   generation and the focused field ID. The C widget owns committed text.
   Acknowledge edits before replacing the IME's speculative context. Masked
   fields expose neither surrounding text nor selection offsets.
   Publish a copied semantics tree only to an active provider. Resolve
   actions against the live tree and reject invalidated callbacks.
6. In an Android application the text adapter asks AFontMatcher for a
   primary instance and missing codepoints. Standalone processes with
   no application target SDK use ASystemFontIterator and HarfBuzz metadata.
   Retain the collection index and variation coordinates.
   Check actual coverage because the matcher can return a replacement glyph.
   Keep font rasterization, shaping, layout and application binding shared.
7. Admit one window loop per process, matching the shared event and wakeup
   queues. A rejected second Activity must still acknowledge glue commands
   through destruction. Keep the worker notification count bounded when
   newer packets replace pending frames. Pause frame scheduling while
   backgrounded. Drop a hidden surface on memory pressure.
8. After native surface loss, attempt one replacement on the live window.
   Bound consecutive out-of-date generations between successful presents.
   When a device is lost, stop using it even if window destruction raced
   the failing frame. Allow one cold device restart per run only for hosts
   that explicitly support repeated start and stop. A failed restart ends
   the run. Keep small versioned instance state in the Android owner. The
   glue copies bytes on save and the application restores them before the
   first resume. GPU resources and editor secrets stay out of saved state.
9. Build a stock NativeActivity for the Canvas demo and include framework
   sources in the UI package. Install those sources and R8 rules with the
   Android window SDK. Keep packaged validation layers, test hooks,
   instrumentation and local signing keys out of release APKs. Verify both
   APK alignment and ELF segments, manifest, DEX, dependencies and exports
   against the packaged artifacts. Release signing belongs to the distributor.
10. Amend ADR-0212 §3 narrowly for the private Vulkan tile binning kernels.
    Keep a packed dispatch reference and pass one additional 64-bit device
    address for atomic writes to their shared scratch allocation. Keep all
    offsets, resources in public shader records, graphics buffer reads and
    custom shader interfaces unchanged. The count and scatter kernels use
    the same implementation on Linux and Android. Retain the handle-based
    atomic helper on the other shader targets.
11. Separate the checks that can run for every change from those that
    require an attached device. Reuse the desktop GPU tests and shader
    fixtures in the Android test plan. A device run must account for every
    planned test, exercise both Activity profiles with validation enabled
    and disabled, and match installed packages to their local digests.
    Keep device automation on a dedicated runner for trusted revisions.
    Record the revision, local changes, device capabilities and observed
    transitions. Keep signing material and raw runner logs private.
    [ADR-0226](0226-android-device-qualification.md) details runner
    isolation and the optional release check.

## Alternatives and evidence

- An Activity creating VkSurfaceKHR directly could exercise gfx interop.
  It would duplicate extension policy and move recovery outside gfx.
  Rebinding the underlying handle in place would invalidate outstanding
  canvas references. The existing reference graph already represents the
  ownership boundary.
- Recreating the device on every resume invalidates retained resources.
  Ignoring every suboptimal result misses orientation changes, while
  rebuilding for each one can repeat indefinitely on an unchanged display.
- On a Mali-G610 MC2 the display reported a new transform before the
  extent settled. A later successful present scaled landscape buffers into
  a portrait window without a validation error. Comparing only on
  `SUBOPTIMAL` missed this case. On Android compare the current extent and
  transform after every window present. One extra capabilities query per
  displayed frame avoids idle polling and blind resize on OS notifications.
  Verify orientation using actual pixels as well as presentation results.
- Select a supported format in the requested color space, negotiate alpha
  from the supported bits and use FIFO for vsync. An sRGB view does the
  transfer conversion in hardware. A UNORM view needs the shader transfer.
  A copy destination can use the persistent content image without sampling
  swapchain images. When copy support is absent, a sampleable attachment can
  render directly and replay missed damage. Only direct rendering needs
  per-image sampler bindings. Reject a surface that permits neither path.
  Use the active transform and swap the fixed extent axes for quarter turns.
- Adreno 740 driver `0x802a4001` failed to link exactly the count and
  scatter pipelines among 12 compute modules. The failure reproduced with
  valid SPIR-V, a fixed-size descriptor array, explicit non-uniform indexing
  and pipeline optimization disabled. Removing the indexed atomic destination
  isolated the driver failure. A single extra address for the existing scratch
  allocation compiled and passed the unchanged GPU versus CPU oracle. The
  selector already requires buffer device address. This avoids a driver
  allowlist, another per-frame descriptor set and a second rasterizer.
  Guard offset range before dispatch. Recheck every GPU family after this
  change, including devices that passed the previous shader.
- BGRA8 color attachment support does not establish storage image support.
  Compare the full requested usage with the format flags before allocation.
  This permits ordinary BGRA8 display on the Adreno device while rejecting
  its unsupported compute-write request.
- An alternate mobile shader profile would also change custom effects.
  The initial Mali-G610 MC2 reports a 256-byte push limit and 1024 compute
  invocations per group. Preserve the 160-byte contract and gather further
  device evidence before introducing another ABI.
- Discarding persistent color after a frame breaks incremental rendering.
  Keep the existing discard after MSAA resolve. Measure linear working
  images and presentation copies on target hardware before changing them.
  The 2D path needs no depth or stencil attachment. It requires no wireframe,
  wide lines, geometry shaders or BC-compressed assets. Custom assets enter
  as bytes or decoded pixels. The host owns APK asset access.

- A native key queue cannot represent a composing range, reconversion or
  a virtual accessibility hierarchy. A second renderer or a second text
  model would introduce two owners. Use a transparent framework View and
  retain the NativeActivity surface and the existing C layout. The Canvas
  variant needs neither Java bytecode nor platform service bindings.
- The system matcher expects a framework font collection. On the test
  phone every standalone text test faulted inside Minikin while the APK
  worked. The NDK's unknown-target-SDK sentinel distinguishes this case
  before calling the matcher. The iterator ranks available faces by
  family, style, weight and coverage. It cannot reproduce every OEM alias.
  Keep private font dependencies inside the shared Android text library.
- A blanket retry on device loss would run application callbacks again
  without knowing whether they can reconstruct external resources.
  Fault injection at the example's link boundary tests the full host path
  without adding a production switch to gfx. Separate Vulkan tests inject
  failures in fence wait, recording and submission.
- A successful build cannot expose a driver's pipeline failure. A matching
  screenshot alone can survive window loss, and a log can still contain a
  prior process's first frame. Require the latest live generation to present
  after rotation and again after Home, then inspect the pixels. Use the
  instrumentation process's own PID to check injected failures. Treat a
  short display interval sample as diagnostic evidence only.
- The sum of per-type descriptor limits need not fit the shared set or
  stage. Plan all bindings together. Probe layouts above the guaranteed
  set size before falling back to smaller counts. Capping every layout at
  the guarantee exhausted sampler slots on Intel ARL. Reclaim completed
  resources under slot pressure without forcing device idle.

## Consequences

Applications that handle presentation failures directly must distinguish
resize from native surface replacement. The five-library graph is preserved.
A cross build cannot establish an Android support tier under
[ADR-0202](0202-platform-support-tiers-and-thin-backends.md#architectural-decisions).
Run the selected native tests through ADB with a required GPU, the same
CPU reference images and unchanged tolerances. A missing device or a
skipped binary fails that suite. CI cross-compiles the tests separately.
Record the OS, driver, layer status, actual presentation and window
transitions separately from the build result. The
[device procedure](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/how-to/run-on-android.md#verify-presentation-and-recovery)
checks a running Activity with and without the UI stack.

## References

- [NDK window callback lifetime](https://developer.android.com/ndk/reference/struct/a-native-activity-callbacks)
- [Android Vulkan pre-rotation](https://developer.android.com/games/optimize/vulkan-prerotation)
- [Validation layers](https://developer.android.com/ndk/guides/graphics/validation-layer)
- [Android framework NativeActivity](https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/core/java/android/app/NativeActivity.java)
- [InputConnection](https://developer.android.com/reference/android/view/inputmethod/InputConnection)
- [Window insets](https://developer.android.com/develop/ui/views/layout/edge-to-edge)
- [Android page size compatibility](https://developer.android.com/guide/practices/page-sizes)
- [Vulkan limits](https://docs.vulkan.org/spec/latest/chapters/limits.html)
- [NDK target SDK detection](https://developer.android.com/ndk/reference/group/apilevels)
- [NDK fonts](https://developer.android.com/ndk/reference/group/font)
- [Framework font lookup](https://android.googlesource.com/platform/frameworks/base/+/main/native/android/system_fonts.cpp)
