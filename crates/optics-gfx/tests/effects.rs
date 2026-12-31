//! Vulkan effect ownership and deferred Canvas sampling.
#![cfg(optics_vulkan)]

mod common;

use optics_gfx::{
    BlurFilter, Canvas, CanvasPassOptions, Error, Format, Image, ShadowFilter, ShadowParams,
    Surface, effect_shadow, sys,
};

#[test]
fn shadow_lease_keeps_its_pool_alive_for_promotion() {
    let Some(device) = common::headless_device(1) else {
        return;
    };
    let input = Image::from_bytes(&device, 8, 8, Format::Rgba8Unorm, &[255; 256]).unwrap();
    let mut cmd = std::ptr::null_mut();
    // SAFETY: the device and mask outlive this single synchronous submission.
    // No other effect calls or pool resets occur on this device.
    let lease = unsafe {
        Error::check_raw(sys::optics_gfx_oneshot_begin(device.as_raw(), &mut cmd)).unwrap();
        let lease = effect_shadow(cmd, &input, ShadowParams::default());
        Error::check_raw(sys::optics_gfx_oneshot_submit_and_end(device.as_raw(), cmd)).unwrap();
        lease.unwrap()
    };
    device.wait_idle().unwrap();
    drop(input);
    drop(device);
    let promoted = lease.promote().unwrap();
    drop(lease);
    assert_eq!(promoted.size(), (8, 8));
}

#[test]
fn deferred_outputs_can_be_sampled_by_canvas() {
    let Some(device) = common::headless_device(1) else {
        return;
    };
    let surface = Surface::offscreen_readback(&device, 16, 8).unwrap();
    let mut canvas = Canvas::new(&surface).unwrap();
    let mask = Image::from_bytes(&device, 8, 8, Format::Rgba8Unorm, &[255; 256]).unwrap();
    let mut blur = BlurFilter::new(&device).unwrap();
    let mut shadow = ShadowFilter::new(&device).unwrap();
    let mut frame = surface.begin_frame().unwrap();
    let white = blur.apply(&frame, &mask, 1.).unwrap();
    let black = shadow
        .apply(&frame, &mask, ShadowParams::default())
        .unwrap();
    white.materialize(&mut frame).unwrap();
    black.materialize(&mut frame).unwrap();

    let session = canvas
        .begin_session(
            &mut frame,
            CanvasPassOptions {
                clear: Some(0xffff0000),
                ..Default::default()
            },
        )
        .unwrap();
    white.draw(&session, 0., 0., 8., 8.);
    black.draw(&session, 8., 0., 8., 8.);
    session.end().unwrap();
    frame.submit().unwrap().present().unwrap();
    let mut pixels = [0; 16 * 8 * 4];
    surface.read_pixels(&mut pixels).unwrap();
    assert_eq!(&pixels[16..20], &[255; 4]);
    assert_eq!(&pixels[48..52], &[0, 0, 0, 255]);
}
