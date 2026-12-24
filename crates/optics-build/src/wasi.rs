//! A WASI build must never discover the host's native Meson tree or GPU SDK.

use super::{
    LinkMode, bindings_builder, discover_optics_checkout, env_flag_set, non_empty_env_path,
    requested_link_mode,
};
use std::path::PathBuf;
use std::{env, fs, process::Command};

/// Build or consume a wasm32-wasip1 gfx SDK and bind its installed headers.
/// Both backends have the same public C API and always link statically.
#[must_use]
pub fn wasi_gfx_bindgen() -> bindgen::Builder {
    for var in [
        "WASI_SDK_PATH",
        "OPTICS_WEBGPU",
        "OPTICS_PREBUILT_DIR",
        "OPTICS_SOURCE_DIR",
        "OPTICS_NO_AUTO_BUILD",
        "OPTICS_USE_INSTALLED",
        "OPTICS_GFX_USE_INSTALLED",
        "OPTICS_STATIC",
        "OPTICS_DYNAMIC",
        "PKG_CONFIG_ALL_STATIC",
        "PKG_CONFIG_ALL_DYNAMIC",
    ] {
        println!("cargo:rerun-if-env-changed={var}");
    }
    assert_ne!(
        requested_link_mode().mode,
        LinkMode::Dynamic,
        "wasm32-wasip1 requires static Optics"
    );
    let sdk = non_empty_env_path("WASI_SDK_PATH").unwrap_or_else(|| PathBuf::from("/opt/wasi-sdk"));
    let sysroot = sdk.join("share/wasi-sysroot");
    assert!(
        sysroot.is_dir(),
        "Set WASI_SDK_PATH to the WASI SDK installation directory"
    );
    let backend = if env_flag_set("OPTICS_WEBGPU") {
        "webgpu"
    } else {
        "cpu"
    };
    let prebuilt = non_empty_env_path("OPTICS_PREBUILT_DIR");
    let external = prebuilt.is_some();
    let prefix = prebuilt.unwrap_or_else(|| build(backend));
    let lib = prefix.join("lib");
    let include = prefix.join("include");
    let archive = lib.join("liboptics_gfx.a");
    let pc = lib.join("pkgconfig/optics-gfx.pc");
    let metadata = fs::read_to_string(&pc).unwrap_or_else(|e| panic!("{}: {e}", pc.display()));
    let version = env::var("CARGO_PKG_VERSION").expect("CARGO_PKG_VERSION");
    assert!(
        matches_sdk(&metadata, &version, backend),
        "{} must describe the Optics {version} WASI {backend} build",
        pc.display()
    );
    assert!(archive.is_file(), "missing {}", archive.display());
    assert!(
        include.join("optics/gfx.h").is_file(),
        "missing Optics headers in {}",
        include.display()
    );

    println!("cargo:rerun-if-changed=wrapper.h");
    // An auto-build owns the archive and .pc in OUT_DIR. Only external
    // artifacts are inputs. Watching generated outputs forces every rebuild.
    if external {
        println!("cargo:rerun-if-changed={}", pc.display());
        println!("cargo:rerun-if-changed={}", archive.display());
    }
    println!("cargo:link_mode=static");
    println!("cargo:include_paths={}", include.display());
    println!("cargo:link_paths={}", lib.display());
    println!("cargo:rustc-link-search=native={}", lib.display());
    println!("cargo:rustc-link-lib=static=optics_gfx");

    bindings_builder()
        .clang_arg("--target=wasm32-wasip1")
        .clang_arg(format!("--sysroot={}", sysroot.display()))
        .clang_arg(format!("-I{}", include.display()))
        .clang_args(["-DOPTICS_GFX_NATIVE=1", "-DOPTICS_GFX_STATIC=1"])
}

fn build(backend: &str) -> PathBuf {
    assert!(
        ![
            "OPTICS_NO_AUTO_BUILD",
            "OPTICS_USE_INSTALLED",
            "OPTICS_GFX_USE_INSTALLED"
        ]
        .into_iter()
        .any(env_flag_set),
        "Set OPTICS_PREBUILT_DIR to a WASI SDK prefix when auto-building is disabled"
    );
    let root = discover_optics_checkout("gfx").expect(
        "Provide an Optics checkout via OPTICS_SOURCE_DIR or a WASI prefix via OPTICS_PREBUILT_DIR",
    );
    for entry in [
        "tools/wasm",
        "meson.build",
        "meson_options.txt",
        "libs/version.h",
        "libs/gfx",
    ] {
        println!("cargo:rerun-if-changed={}", root.join(entry).display());
    }
    let prefix = PathBuf::from(env::var_os("OUT_DIR").expect("OUT_DIR")).join(backend);
    let status = Command::new(root.join("tools/wasm/build.sh"))
        .arg(&prefix)
        .arg(backend)
        .status()
        .expect("Failed to run tools/wasm/build.sh");
    assert!(
        status.success(),
        "Optics WASI {backend} build failed with {status}"
    );
    prefix
}

// Check the producer's two literal fields without asking pkg-config to search
// a cross-compilation environment where native packages may also be visible.
fn matches_sdk(pc: &str, version: &str, backend: &str) -> bool {
    let field = |key| {
        pc.lines()
            .find_map(|line| line.strip_prefix(key))
            .map(str::trim)
    };
    field("Version:") == Some(version) && field("backend=") == Some(backend)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn accepts_only_the_requested_wasi_backend_and_version() {
        let pc = "backend=webgpu\nName: optics-gfx\nVersion: 1.2.3\n";
        assert!(matches_sdk(pc, "1.2.3", "webgpu"));
        assert!(!matches_sdk(pc, "1.2.3", "cpu"));
        assert!(!matches_sdk(pc, "1.2.4", "webgpu"));
        assert!(!matches_sdk("Version: 1.2.3", "1.2.3", "cpu"));
    }
}
