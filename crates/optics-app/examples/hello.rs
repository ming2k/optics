//! A real window driven entirely from Rust via app.
//!
//! Requires the full Optics desktop stack and a graphical session.
//! On Linux, use a Wayland compositor and a Vulkan-capable GPU.
//! The closure keeps the application state across frames.

use optics_app::{Application, Config, window};

fn main() -> Result<(), optics_app::RunError> {
    let mut wrap = true;
    let mut zoom = 1.5f32;

    println!(
        "optics-window {} (backend: {}). System colour scheme: {:?}",
        window::version(),
        window::backend_name(),
        window::query_system_color_scheme()
    );

    let cfg = Config::new("optics-app — hello")?.size(720, 480);
    Application::run(cfg, |f, _| {
        f.column().show(|f| {
            f.label("Hello, Optics");
            f.label("Cross-platform application shell over gfx / text / window / ui");
            f.separator();
            f.checkbox("Wrap", &mut wrap);
            f.slider("Zoom", &mut zoom, 0.5, 4.0);

            if f.button("Pick a file") {
                match window::pick_file(Some("Pick")) {
                    Some(uri) => println!("picked: {uri}"),
                    None => println!("cancelled"),
                }
            }
        });
    })
}
