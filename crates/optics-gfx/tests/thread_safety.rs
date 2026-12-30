//! Static and runtime assertions for the crate's thread-safety contracts
//! (mirroring docs/reference/thread-safety.md).

#[cfg(optics_vulkan)]
mod common;

fn assert_send<T: Send>() {}
fn assert_sync<T: Sync>() {}

#[test]
fn test_thread_safety_invariants() {
    assert_send::<optics_gfx::Device>();
    assert_sync::<optics_gfx::Device>();

    assert_send::<optics_gfx::Sampler>();
    assert_sync::<optics_gfx::Sampler>();

    assert_send::<optics_gfx::IccProfile>();
    assert_sync::<optics_gfx::IccProfile>();

    assert_send::<optics_gfx::DisplayList>();
    assert_sync::<optics_gfx::DisplayList>();

    assert_send::<optics_gfx::Readback>();
}

#[cfg(optics_vulkan)]
#[test]
fn retained_host_device_outlives_the_original_owner() {
    use optics_gfx::{Device, Surface};

    let Some(owner) = common::headless_device(1) else {
        return;
    };
    let retained = {
        // SAFETY: owner outlives this borrowed callback view.
        let view = unsafe { Device::borrow_raw(owner.as_raw()) };
        view.retain()
    };
    assert_eq!(retained.as_raw(), owner.as_raw());
    drop(owner);
    let _surface = Surface::offscreen_readback(&retained, 8, 8).unwrap();
    retained.wait_idle().unwrap();
}
