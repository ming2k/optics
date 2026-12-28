//! Build script for `optics-text-sys`.

use optics_build::{SysLibConfig, probe_and_link, write_bindings};

fn main() {
    let probed = probe_and_link(&SysLibConfig {
        pkg_name: "optics-text",
        env_prefix: "OPTICS_TEXT",
        dep_env_prefixes: &["OPTICS_GFX"],
        include_libs: &["text", "gfx"],
        extra_pkg_config_includes: &[],
    });

    let bindings = probed
        .bindgen_builder()
        .allowlist_function("optics_text_.*")
        .allowlist_type("optics_text_.*")
        .allowlist_var("OPTICS_TEXT_.*")
        // optics_text_family is extensible at runtime (ADR-0208, ADR-0228):
        // optics_text_register_font_family hands out generational handles past
        // OPTICS_TEXT_FAMILY_CUSTOM_BASE that must stay UB-free in Rust.
        .newtype_enum("optics_text_family")
        .blocklist_type("optics_gfx_.*")
        .blocklist_function("optics_gfx_.*")
        .blocklist_var("OPTICS_GFX_.*")
        .raw_line(
            "pub use optics_gfx_sys::{optics_gfx_arena, optics_gfx_canvas, optics_gfx_color, \
             optics_gfx_device, optics_gfx_encoder, optics_gfx_frame, optics_gfx_result};",
        )
        .layout_tests(true)
        .generate()
        .expect("bindgen failed to generate text bindings");

    write_bindings(&bindings);
}
