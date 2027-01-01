//! Relay rpaths from `optics-gfx-sys` and republish for downstream crates.

fn main() {
    println!("cargo::metadata=ycbcr=1");
    println!("cargo::metadata=storage_kernel=1");
    // Keep the Vulkan wrappers, their tests and downstream feature metadata
    // in sync with the two native Vulkan backends built by Meson.
    println!("cargo::rustc-check-cfg=cfg(optics_vulkan)");
    if matches!(
        std::env::var("CARGO_CFG_TARGET_OS").as_deref(),
        Ok("linux" | "android")
    ) {
        println!("cargo::rustc-cfg=optics_vulkan");
        println!("cargo::metadata=compute_submit=1");
    }
    optics_build::relay_rpaths(&["DEP_OPTICS_GFX_RPATHS"], true);
}
