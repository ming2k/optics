//! Regression test for `SurfaceColorOptions::offscreen_formats` lifetimes.
//!
//! The format list is translated into a temporary `Vec` of C enum values and
//! its pointer is carried in the pNext chain. The Vec must stay alive until
//! `optics_gfx_surface_create` returns; a previous version built it inline in
//! the extension expression, so the pointer was already dangling when the C
//! library read it. Run this file under Valgrind to see the difference.

mod common;

use optics_gfx::{ColorSpace, Format, Surface, SurfaceColorOptions};

#[cfg(optics_vulkan)]
#[test]
fn depth_attachments_must_belong_to_the_recording_device() {
    use optics_gfx::{ColorLoad, Device, Error, Image, Target, sys};
    let Some(device) = common::headless_device(1) else {
        return;
    };
    let depth = |device: &Device| {
        [Format::D32Sfloat, Format::D24UnormS8, Format::D32SfloatS8]
            .into_iter()
            .find_map(|format| Target::depth(device, 16, 16, format).ok())
            .expect("a supported depth format")
    };
    let surface = Surface::offscreen(&device, 16, 16).unwrap();
    let image = Image::render_target(&device, 16, 16, Format::Rgba8Unorm).unwrap();
    let local = depth(&device);
    let cpu = Target::create_cpu(16, 16).unwrap();
    let other = Device::new(true, &[], &[], 1).unwrap();
    let foreign = depth(&other);
    let clear = ColorLoad::Clear([0.0, 0.0, 0.0, 1.0]);
    let mut frame = surface.begin_frame().unwrap();
    for bad in [&cpu, &foreign] {
        let rejected = Some(Error(
            sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_ARGUMENT,
        ));
        assert_eq!(frame.begin_render_pass(bad, clear).err(), rejected);
        assert_eq!(
            frame.begin_image_render_pass(&image, bad, clear).err(),
            rejected
        );
    }
    frame
        .begin_image_render_pass(&image, &local, clear)
        .unwrap()
        .end();
    frame.begin_render_pass(&local, clear).unwrap().end();
    drop(local);
    frame.submit().unwrap().present().unwrap();
}

#[test]
fn offscreen_formats_outlive_the_surface_create_call() {
    let Some(device) = common::headless_device(0) else {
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
