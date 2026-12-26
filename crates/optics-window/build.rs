//! Relay rpaths from `optics-window-sys` and republish for downstream crates.

fn main() {
    println!("cargo::metadata=frame_hints=1");
    optics_build::relay_rpaths(&["DEP_OPTICS_WINDOW_RPATHS"], true);
}
