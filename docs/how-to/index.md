# How-To Guides

Task-oriented problem-solving recipes for common rendering, layout, and visual computing workflows in Optics. Each guide assumes you have built the repository and completed [Getting Started](../tutorials/index.md).

---

## Guides Directory

| Guide | Solves |
| :--- | :--- |
| **[Build from a release archive](use-release-archive.md)** | Verify the download and use Meson, Cargo or Flatpak without Slang. |
| **[Build and Run from Source](build-and-run.md)** | Configure a build, run the windowed and headless examples, read the startup handshake, and report a run result. |
| **[Run Optics on Android](run-on-android.md)** | Build an arm64-v8a NativeActivity APK and verify Vulkan presentation across rotation and window replacement. |
| **[Record and Present a Frame](record-and-present-a-frame.md)** | Execute the standard 5-call Vulkan frame lifecycle: acquire, begin, draw, end, present. |
| **[Run and Explore Examples](run-and-explore-examples.md)** | Build and interact with the showcase gallery and minimal starters. |
| **[Provide window decorations](window-decorations.md)** | Render window controls when the compositor delegates the frame to the client. |
| **[Set pointer cursors](set-pointer-cursors.md)** | Choose hover and drag hints, override standard images, and switch between custom tools. |
| **[Inspect and Debug a UI](inspect-ui.md)** | Enable runtime DevTools (`Ctrl+Shift+I` / `Cmd+Option+I`), configure compile-time gating, use zero-damage visual overlays, and query the public UI introspection API. |
| **[Use Optics from a Rust Project](use-optics-from-rust.md)** | Add an `optics-*` crate to an external Cargo project: build the C libraries at the matching version, point the build at them, and run the result. |
| **[Choose a Static or Shared Link](choose-a-static-or-shared-link.md)** | Link the shared objects (the default) or embed the archives with the `static` feature: precedence, how the probe decides, and link-failure triage. |
| **[Apply a Blur Effect](apply-a-blur-effect.md)** | Run an exact separable Gaussian or dual-pass blur on a `optics_gfx_image` and manage transient targets. |
| **[Write a Custom Image Effect](write-a-custom-effect.md)** | Author your own GPU effect (a lens, a frost, a grade) against the published bindless contract, and register it as a deferred pass so unsampled work costs nothing. |
| **[Render a Canvas in a browser](render-in-browser.md)** | Build WASI gfx and use CPU pixels or WebGPU presentation with Rust or C. |
| **[Render on the CPU (No GPU)](render-on-cpu.md)** | Execute headless 2D canvas drawing on the CPU via `<optics/gfx/canvas_cpu.h>` without a Vulkan ICD. |
| **[Render Offscreen (No Window)](render-offscreen.md)** | Render 2D vector content into an offscreen image target and read back pixels for tests. |
| **[Manage Color](manage-color.md)** | Work with linear RGBA16F intermediate buffers, ICC color profiles, and calibrated presentation. |

For deep architectural rationale and design principles, consult the [Explanation Articles](../explanation/index.md).
For technical API and symbol signatures, consult the [Reference Specifications](../reference/index.md).
