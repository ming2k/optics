//! Raw FFI bindings to `liboptics_gfx`.
//!
//! Generated at build time by bindgen from the gfx public headers
//! (`canvas.h`, `canvas_cpu.h`, `compute.h`, `core.h`, `curve.h`, `dmabuf.h`,
//! `effect.h`, `math.h`, `observe.h`, `profile.h`, `sdf.h`, `shader_abi.h`,
//! `vulkan.h`). Native builds resolve headers through pkg-config and support
//! `OPTICS_GFX_SOURCE_DIR` for an explicit checkout.
//!
//! For `wasm32-wasip1`, set `WASI_SDK_PATH` to the WASI SDK installation.
//! Cargo builds a static CPU library by default. Set `OPTICS_WEBGPU=1` for the
//! WebGPU backend. `OPTICS_PREBUILT_DIR` selects a matching installation from
//! `tools/wasm/build.sh` instead of building from source.
//!
//! This crate is `unsafe` by nature; prefer the safe `optics-gfx` wrapper crate
//! for application code.
#![allow(non_upper_case_globals)]
#![allow(non_camel_case_types)]
#![allow(non_snake_case)]
#![allow(dead_code)]
#![allow(clippy::all)]

include!(concat!(env!("OUT_DIR"), "/bindings.rs"));
