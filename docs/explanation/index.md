# Explanation & Conceptual Architecture

Start with [Application architecture](application-architecture.md) to see how Optics works with a game engine, a native host such as Portico or an offscreen target.

---

## Articles Directory

| Article | Explains |
| :--- | :--- |
| **[Canvas passes, display lists and caching](rendering-model.md)** | When to draw directly, reuse a command list or replay cached geometry. |
| **[Geometry & Coverage Algorithms](geometry-and-coverage.md)** | Map of 2D geometry representations: Bézier curves, analytic curve kernels, distance fields, and rasterization coverage. |
| **[Vulkan Backend Architecture](vulkan-backend.md)** | Pure Vulkan 1.3 RHI design, dynamic rendering, timeline semaphores, descriptor sets, and pipeline caches. |
| **[Rust Bindings Architecture](rust-bindings.md)** | Design of idiomatic, safe Rust crates under `crates/` with zero-overhead C ABI interop. |

For ratified architectural decisions and historical context, consult the [Architecture Decision Records](../adr/index.md).
