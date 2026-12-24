//! Browser consumer of the safe Rust API. The host owns scheduling and readback.
#![cfg(target_os = "wasi")]

use optics_gfx::sys::optics_gfx_result::{
    OPTICS_GFX_ERROR_INVALID_STATE, OPTICS_GFX_ERROR_UNSUPPORTED,
};
use optics_gfx::{Canvas, CanvasPassOptions, Device, Error, Surface, rgba};
use std::cell::Cell;

thread_local! {
    static SURFACE: Cell<Option<Surface>> = const { Cell::new(None) };
}

fn draw(token: u32) -> Result<(), Error> {
    let device = Device::webgpu()?;
    assert_eq!(device.wait_idle(), Err(Error(OPTICS_GFX_ERROR_UNSUPPORTED)));
    let surface = Surface::webgpu(&device, token, 13, 9)?;
    let mut canvas = Canvas::new(&surface)?;

    // A failed submission and an early return must both release the only slot.
    assert_eq!(
        surface.begin_frame()?.submit().err(),
        Some(Error(OPTICS_GFX_ERROR_INVALID_STATE))
    );
    drop(surface.begin_frame()?);

    let mut frame = surface.begin_frame()?;
    let pass = canvas.begin_session(
        &mut frame,
        CanvasPassOptions {
            clear: Some(rgba(0, 0, 255, 255)),
            ..Default::default()
        },
    )?;
    pass.fill_rect(0.0, 0.0, 4.0, 4.0, rgba(255, 0, 0, 255));
    pass.end()?;
    frame.submit()?.present()?;
    // Keep only the surface alive for the asynchronous host snapshot.
    SURFACE.set(Some(surface));
    Ok(())
}

#[unsafe(no_mangle)]
pub extern "C" fn render(token: u32) -> u32 {
    draw(token).map_or_else(|err| err.0 as u32, |()| 0)
}

#[unsafe(no_mangle)]
pub extern "C" fn release() {
    SURFACE.set(None);
}
