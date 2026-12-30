use optics_gfx::Device;

/// Allow hosts without a GPU to run the CPU tests. A required GPU must
/// produce a usable device, including on Android's native test runner.
pub fn headless_device(frames_in_flight: u32) -> Option<Device> {
    match Device::new(true, &[], &[], frames_in_flight) {
        Ok(device) => Some(device),
        Err(err) if std::env::var_os("OPTICS_TEST_REQUIRE_GPU").is_none() => {
            eprintln!("skipping headless GPU test: {err}");
            None
        }
        Err(err) => panic!("required headless GPU unavailable: {err}"),
    }
}
