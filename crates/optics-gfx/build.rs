//! Relay rpaths from `optics-gfx-sys` and republish for downstream crates.

fn main() {
    println!("cargo::metadata=ycbcr=1");
    optics_build::relay_rpaths(&["DEP_OPTICS_GFX_RPATHS"], true);
}
