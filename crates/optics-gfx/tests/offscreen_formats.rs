//! Regression test for `SurfaceColorOptions::offscreen_formats` lifetimes.
//!
//! The format list is translated into a temporary `Vec` of C enum values and
//! its pointer is carried in the pNext chain. The Vec must stay alive until
//! `optics_gfx_surface_create` returns; a previous version built it inline in
//! the extension expression, so the pointer was already dangling when the C
//! library read it. Run this file under Valgrind to see the difference.

use optics_gfx::{ColorSpace, Device, Format, Surface, SurfaceColorOptions};

#[test]
fn offscreen_formats_outlive_the_surface_create_call() {
    let Ok(device) = Device::new(true, &[], &[], 0) else {
        eprintln!("skipping: no Vulkan device");
        return;
    };

    let formats = [Format::Rgba8Unorm, Format::Bgra8Unorm];
    let surface = Surface::offscreen_with_color_options(
        &device,
        64,
        64,
        SurfaceColorOptions {
            color_spaces: &[ColorSpace::SRGB],
            offscreen_formats: &formats,
            ..Default::default()
        },
    )
    .expect("offscreen surface with an explicit format list");

    assert!(
        matches!(surface.format(), Format::Rgba8Unorm | Format::Bgra8Unorm),
        "gfx picked a format outside the requested list: {:?}",
        surface.format()
    );
}
