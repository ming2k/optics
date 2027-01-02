//! Safe Rust bindings to **gfx** for CPU, native GPU and WebGPU rendering.
//!
//! This crate wraps [`optics_gfx_sys`] with RAII handles and a Rust error type.
//! The host owns the native window and schedules frames. Optics manages
//! the rendering device, surfaces, GPU synchronization and presentation.
//! [`IndexedPipeline`] draws depth-tested triangles on supported backends.
//! The application supplies geometry, transforms and scene logic.
//!
//! For 2D drawing, create a [`Canvas`] on a GPU [`Surface`] with [`Canvas::new`]
//! or use [`Canvas::new_cpu`] without a GPU or window. Both accept the same
//! drawing calls between [`Canvas::begin_session`] and [`CanvasSession::end`].
//! Borrow CPU pixels with [`Canvas::pixels`] or copy them with [`Canvas::read_pixels`].
//!
//! Modules mirror the C headers: devices and surfaces, frames and render
//! targets, the canvas and its display lists, paints and paths, images,
//! samplers, Vulkan effects on Linux and Android, and Linux dma-buf interop. Everything is
//! re-exported at the crate root.

#![deny(rust_2018_idioms)]

use std::fmt;
use std::marker::PhantomData;
#[cfg(unix)]
use std::os::fd::{AsRawFd, FromRawFd, IntoRawFd, OwnedFd};

/// Raw-bindings escape hatch, shared with the other safe crates. Kept `pub`
/// (not `pub(crate)`) deliberately: a thin binding ecosystem needs one
/// documented way to reach a symbol the safe layer has not wrapped yet, and
/// every such use is inherently `unsafe`.
pub use optics_gfx_sys as sys;

/// Version of the native headers used to generate these bindings.
/// Each native library must match its own headers, including the patch level.
pub const HEADER_VERSION: (u32, u32, u32) = (
    sys::OPTICS_GFX_VERSION_MAJOR,
    sys::OPTICS_GFX_VERSION_MINOR,
    sys::OPTICS_GFX_VERSION_PATCH,
);

/// Check the loaded library before passing it any version-sensitive descriptors.
#[must_use]
pub fn version_matches_headers() -> bool {
    let (major, minor, patch) = HEADER_VERSION;
    version_check(major, minor, patch)
}

/// Library version string, from the linked library — the same value C's `OPTICS_GFX_VERSION_NUMBER` macros
/// describe. Compare this with the text library version at startup to
/// detect a mixed-version process.
pub fn version() -> &'static str {
    // SAFETY: optics_gfx_version_string returns a static NUL-terminated string.
    unsafe { std::ffi::CStr::from_ptr(sys::optics_gfx_version_string()) }
        .to_str()
        .unwrap_or("<invalid>")
}

/// Packed monotonic version of the linked library (the runtime form of
/// `OPTICS_GFX_VERSION_NUMBER`): `major << 16 | minor << 8 | patch`.
pub fn version_number() -> u32 {
    // SAFETY: pure query.
    unsafe { sys::optics_gfx_version_number() }
}

/// Return true only when the linked library matches all three version components.
pub fn version_check(major: u32, minor: u32, patch: u32) -> bool {
    // SAFETY: pure query; the C signature takes int32s.
    unsafe { sys::optics_gfx_version_check(major as i32, minor as i32, patch as i32) }
}

mod canvas;
mod canvas_commands;
mod color;
#[cfg(optics_vulkan)]
mod compute;
mod corner_radii;
mod device;
mod display_list;
mod dmabuf;
#[cfg(optics_vulkan)]
mod effect;
mod error;
mod format;
mod frame;
mod image;
mod indexed;
mod paint;
mod sampler;
mod storage_kernel;
mod surface;
mod target;
#[cfg(test)]
mod tests;

pub use canvas::*;
pub use canvas_commands::{GlyphQuad, ImageDrawOpts};
pub use color::*;
#[cfg(optics_vulkan)]
pub use compute::*;
pub use corner_radii::*;
pub use device::*;
pub use display_list::*;
pub use dmabuf::*;
#[cfg(optics_vulkan)]
pub use effect::*;
pub use error::*;
pub use format::*;
pub use frame::*;
pub use image::*;
pub use indexed::*;
pub use paint::*;
pub use sampler::*;
pub use storage_kernel::*;
pub use surface::*;
pub use target::*;

pub(crate) fn vec3(v: [f32; 3]) -> sys::optics_gfx_vec3 {
    sys::optics_gfx_vec3 {
        x: v[0],
        y: v[1],
        z: v[2],
    }
}

#[cfg(optics_vulkan)]
pub(crate) fn vec4(v: [f32; 4]) -> sys::optics_gfx_vec4 {
    sys::optics_gfx_vec4 {
        x: v[0],
        y: v[1],
        z: v[2],
        w: v[3],
    }
}
