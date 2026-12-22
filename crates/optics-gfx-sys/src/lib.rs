//! Raw FFI bindings to `liboptics_gfx`.
//!
//! Generated at build time by bindgen from the gfx public headers
//! (`canvas.h`, `canvas_cpu.h`, `compute.h`, `core.h`, `curve.h`, `dmabuf.h`,
//! `effect.h`, `math.h`, `observe.h`, `profile.h`, `sdf.h`, `shader_abi.h`,
//! `vulkan.h`), so the bindings always match the C headers
//! pkg-config resolves. Set `OPTICS_GFX_SOURCE_DIR` to pin a specific checkout.
//! This crate is `unsafe` by nature; prefer the safe `optics-gfx` wrapper crate
//! for application code.
#![allow(non_upper_case_globals)]
#![allow(non_camel_case_types)]
#![allow(non_snake_case)]
#![allow(dead_code)]
#![allow(clippy::all)]

include!(concat!(env!("OUT_DIR"), "/bindings.rs"));
