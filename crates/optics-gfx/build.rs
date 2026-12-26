//! Relay rpaths from `optics-gfx-sys` and republish for downstream crates.

fn main() {
    println!("cargo::metadata=ycbcr=1");
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("linux") {
        println!("cargo::metadata=compute_submit=1");
    }
    optics_build::relay_rpaths(&["DEP_OPTICS_GFX_RPATHS"], true);
}
