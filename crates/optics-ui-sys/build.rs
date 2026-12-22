//! Build script for `optics-ui-sys`.

use optics_build::{SysLibConfig, probe_and_link, write_bindings};

fn main() {
    let probed = probe_and_link(&SysLibConfig {
        pkg_name: "optics-ui",
        env_prefix: "OPTICS_UI",
        dep_env_prefixes: &["OPTICS_TEXT", "OPTICS_GFX"],
        include_libs: &["ui", "text", "gfx"],
        extra_pkg_config_includes: &[],
        headers: &[
            "ui.h",
            "ui/devtools.h",
            "ui/export.h",
            "ui/icon.h",
            "ui/motion.h",
            "ui/patterns.h",
        ],
    });

    let bindings = probed
        .bindgen_builder()
        .allowlist_function("optics_ui_.*")
        .allowlist_type("optics_ui")
        .allowlist_type("optics_ui_.*")
        .allowlist_var("OPTICS_UI_.*")
        // Header-only motion primitives (<optics/ui/motion.h>) live in pure Safe Rust
        // under `optics_ui::motion` (ADR-0177); exclude them from FFI bindings.
        .blocklist_type("optics_ui_spring")
        .blocklist_type("optics_ui_spring_params")
        .blocklist_type("optics_ui_hysteresis.*")
        .blocklist_function("optics_ui_spring_.*")
        .blocklist_function("optics_ui_hysteresis_.*")
        .blocklist_function("optics_ui_motion_.*")
        .blocklist_function("optics_ui_ease_.*")
        .blocklist_function("optics_ui_smoothstep")
        .blocklist_var("OPTICS_UI_MOTION_.*")
        // Opaque handle types and optics_gfx_result are blocklisted and
        // re-exported from optics-gfx-sys; POD value types embedded by-value in
        // ui structs are bound locally so bindgen can emit Copy/Clone/Debug
        // derives for those outer structs.
        .allowlist_type("optics_gfx_color")
        .allowlist_type("optics_gfx_point")
        .allowlist_type("optics_gfx_corner_radii")
        .allowlist_type("optics_gfx_rect")
        .blocklist_type("optics_gfx_canvas")
        .blocklist_type("optics_gfx_device")
        .blocklist_type("optics_gfx_image")
        .blocklist_type("optics_gfx_result")
        .blocklist_function("optics_gfx_.*")
        .blocklist_var("OPTICS_GFX_.*")
        .raw_line(
            "pub use optics_gfx_sys::{optics_gfx_canvas, optics_gfx_color_from_linear, \
             optics_gfx_color_rgba, optics_gfx_color_to_linear, optics_gfx_device, \
             optics_gfx_image, optics_gfx_result, optics_gfx_vec4};",
        )
        // optics_ui_icon_id and optics_ui_text_family are extensible at runtime
        // (optics_ui_icon_register / optics_ui_register_font_family hand out
        // handles beyond the built-in variants), so both must be transparent newtypes.
        .newtype_enum("optics_ui_icon_id")
        .newtype_enum("optics_ui_text_family")
        .layout_tests(true)
        .generate()
        .expect("bindgen failed to generate ui bindings");

    write_bindings(&bindings);
}
