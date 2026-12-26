//! Build script for `optics-gfx-sys`.

use optics_build::{SysLibConfig, probe_and_link, write_bindings};

fn native_bindgen() -> optics_build::bindgen::Builder {
    let vulkan = std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("linux");
    probe_and_link(&SysLibConfig {
        pkg_name: "optics-gfx",
        env_prefix: "OPTICS_GFX",
        dep_env_prefixes: &[],
        include_libs: &["gfx"],
        extra_pkg_config_includes: if vulkan { &["vulkan"] } else { &[] },
    })
    .bindgen_builder()
}

fn main() {
    let builder = match std::env::var("TARGET").as_deref() {
        Ok("wasm32-wasip1") => optics_build::wasi_gfx_bindgen(),
        Ok(target) if target.starts_with("wasm") => {
            panic!("Unsupported Optics WebAssembly target {target}. Use wasm32-wasip1.")
        }
        _ => native_bindgen(),
    };
    let bindings = builder
        // Public gfx surface only; Vk* types are pulled transitively as needed.
        .allowlist_function("optics_gfx_.*")
        .allowlist_type("optics_gfx_.*")
        .allowlist_var("OPTICS_GFX_.*")
        .layout_tests(true)
        .generate()
        .expect("bindgen failed to generate gfx bindings");

    write_bindings(&bindings);
}
