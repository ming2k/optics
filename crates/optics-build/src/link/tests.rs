use super::*;

#[test]
fn library_file_names_match_target_os() {
    assert_eq!(
        shared_lib_file_name("optics_gfx", "linux"),
        "liboptics_gfx.so"
    );
    assert_eq!(
        shared_lib_file_name("optics_gfx", "macos"),
        "liboptics_gfx.dylib"
    );
    assert_eq!(
        shared_lib_file_name("optics_gfx", "windows"),
        "optics_gfx.dll"
    );

    assert_eq!(
        static_lib_file_name("optics_gfx", "linux"),
        "liboptics_gfx.a"
    );
    assert_eq!(
        static_lib_file_name("optics_gfx", "macos"),
        "liboptics_gfx.a"
    );
    assert_eq!(
        static_lib_file_name("optics_gfx", "windows"),
        "liboptics_gfx.a"
    );
    assert_eq!(
        shared_link_file_names("optics_gfx", "windows"),
        vec!["optics_gfx.lib", "liboptics_gfx.dll.a"]
    );
}

fn libs(names: &[&str]) -> Vec<String> {
    names.iter().map(|n| n.to_string()).collect()
}

fn archives(names: &[&str]) -> Vec<(String, PathBuf)> {
    names
        .iter()
        .map(|n| (n.to_string(), PathBuf::from(format!("/b/lib{n}.a"))))
        .collect()
}

#[test]
fn static_closure_names_each_archive_once_at_its_last_position() {
    // pkgconf 1.8 (Ubuntu 24.04) repeats optics-gfx's closure ahead of
    // optics-text's own libraries.
    let libs = libs(&[
        "m",
        "vulkan",
        "optics_gfx",
        "m",
        "optics_text",
        "m",
        "optics_gfx",
        "vulkan",
        "xkbcommon",
    ]);
    let archives = archives(&["optics_text", "optics_gfx"]);
    assert_eq!(
        static_link_lib_directives(&libs, &archives, "linux"),
        [
            "m",
            "vulkan",
            "m",
            "static:-bundle=optics_text",
            "m",
            "static:-bundle=optics_gfx",
            "vulkan",
            "xkbcommon",
        ]
    );
}

#[test]
fn static_closure_without_repeats_is_unchanged() {
    let libs = libs(&["optics_text", "m", "optics_gfx", "vulkan"]);
    let archives = archives(&["optics_text", "optics_gfx"]);
    assert_eq!(
        static_link_lib_directives(&libs, &archives, "linux"),
        [
            "static:-bundle=optics_text",
            "m",
            "static:-bundle=optics_gfx",
            "vulkan",
        ]
    );
}

#[test]
fn static_closure_on_windows_names_archives_verbatim_once() {
    let libs = libs(&["optics_gfx", "optics_text", "optics_gfx"]);
    let archives = archives(&["optics_text", "optics_gfx"]);
    assert_eq!(
        static_link_lib_directives(&libs, &archives, "windows"),
        [
            "static:-bundle,+verbatim=liboptics_text.a",
            "static:-bundle,+verbatim=liboptics_gfx.a",
        ]
    );
}

#[test]
fn system_libdir_filters_standard_unix_dirs_only() {
    assert!(is_system_libdir(Path::new("/usr/lib"), "linux"));
    assert!(is_system_libdir(Path::new("/usr/lib64"), "linux"));
    assert!(is_system_libdir(
        Path::new("/usr/lib/x86_64-linux-gnu"),
        "linux"
    ));
    assert!(is_system_libdir(Path::new("/lib"), "linux"));
    assert!(!is_system_libdir(Path::new("/library"), "linux"));
    assert!(!is_system_libdir(Path::new("usr/lib"), "linux"));
    assert!(!is_system_libdir(Path::new("/usr/lib/optics"), "linux"));
    assert!(!is_system_libdir(Path::new("/usr/local/lib"), "linux"));
    assert!(!is_system_libdir(Path::new("/opt/optics/lib"), "macos"));
    assert!(!is_system_libdir(Path::new("/usr/lib"), "windows"));
}

#[test]
fn dedup_rpaths_preserves_order_and_drops_empty_segments() {
    let input = vec!["/a;/b;;/a".to_string(), "".to_string(), "/b;/c".to_string()];
    assert_eq!(dedup_rpaths(&input), vec!["/a", "/b", "/c"]);
}

fn mode(env_static: Option<&str>, env_dynamic: Option<&str>, feature: bool) -> LinkMode {
    select_link_mode(env_static, env_dynamic, feature).mode
}

#[test]
fn link_mode_defaults_to_dynamic_preferred() {
    assert_eq!(mode(None, None, false), LinkMode::DynamicPreferred);
}

#[test]
fn static_feature_forces_static_and_is_named() {
    let request = select_link_mode(None, None, true);
    assert_eq!(request.mode, LinkMode::Static);
    assert_eq!(
        request.origin.as_deref(),
        Some("the `static` Cargo feature")
    );
}

#[test]
fn environment_overrides_the_feature_in_both_directions() {
    assert_eq!(mode(Some("OPTICS_STATIC"), None, false), LinkMode::Static);
    assert_eq!(
        mode(Some("PKG_CONFIG_ALL_STATIC"), None, false),
        LinkMode::Static
    );
    assert_eq!(mode(None, Some("OPTICS_DYNAMIC"), false), LinkMode::Dynamic);
    assert_eq!(
        mode(None, Some("PKG_CONFIG_ALL_DYNAMIC"), false),
        LinkMode::Dynamic
    );
    // A packager can force a shared link over a dependent's `static` feature.
    assert_eq!(mode(None, Some("OPTICS_DYNAMIC"), true), LinkMode::Dynamic);
    assert_eq!(mode(Some("OPTICS_STATIC"), None, true), LinkMode::Static);
}

#[test]
fn env_flag_treats_unset_empty_zero_and_false_as_disabled() {
    assert!(!is_env_enabled(None));
    assert!(!is_env_enabled(Some(OsStr::new(""))));
    assert!(!is_env_enabled(Some(OsStr::new("0"))));
    assert!(!is_env_enabled(Some(OsStr::new("false"))));
    assert!(!is_env_enabled(Some(OsStr::new("FALSE"))));
    assert!(is_env_enabled(Some(OsStr::new("1"))));
    assert!(is_env_enabled(Some(OsStr::new("true"))));
    assert!(is_env_enabled(Some(OsStr::new("yes"))));
}

#[test]
fn contradictory_environment_is_rejected() {
    let conflict = std::panic::catch_unwind(|| {
        select_link_mode(Some("OPTICS_STATIC"), Some("OPTICS_DYNAMIC"), false)
    });
    let message = *conflict
        .expect_err("a contradictory request must not resolve to a mode")
        .downcast::<String>()
        .expect("panic message is a String");
    assert!(message.contains("OPTICS_STATIC"), "{message}");
    assert!(message.contains("OPTICS_DYNAMIC"), "{message}");
}

fn request(mode: LinkMode) -> LinkRequest {
    LinkRequest {
        mode,
        origin: (mode != LinkMode::DynamicPreferred).then(|| "TEST_SWITCH".to_owned()),
    }
}

fn ready() -> Result<(), String> {
    Ok(())
}

fn unavailable() -> Result<(), String> {
    Err("no archive".to_owned())
}

fn untouched() -> Result<(), String> {
    panic!("the static probe must not run for a shared link")
}

fn resolve(
    mode: LinkMode,
    upstream: Option<Linkage>,
    has_shared: bool,
    static_ready: fn() -> Result<(), String>,
) -> Result<Linkage, String> {
    let upstream = upstream.map(|l| ("optics-gfx-sys".to_owned(), l));
    resolve_linkage(
        "optics-text",
        "[dirs]",
        &request(mode),
        upstream.as_ref(),
        has_shared,
        static_ready,
    )
}

#[test]
fn default_prefers_shared_objects_even_when_archives_exist() {
    assert_eq!(
        resolve(LinkMode::DynamicPreferred, None, true, untouched),
        Ok(Linkage::Dynamic)
    );
}

#[test]
fn default_uses_archives_only_on_a_static_only_tree() {
    assert_eq!(
        resolve(LinkMode::DynamicPreferred, None, false, ready),
        Ok(Linkage::Static)
    );
    let err = resolve(LinkMode::DynamicPreferred, None, false, unavailable).unwrap_err();
    assert!(err.contains("neither dynamically nor statically"), "{err}");
}

#[test]
fn explicit_modes_never_degrade() {
    assert_eq!(
        resolve(LinkMode::Static, None, true, ready),
        Ok(Linkage::Static)
    );
    let err = resolve(LinkMode::Static, None, true, unavailable).unwrap_err();
    assert!(
        err.contains("TEST_SWITCH") && err.contains("no archive"),
        "{err}"
    );

    assert_eq!(
        resolve(LinkMode::Dynamic, None, true, untouched),
        Ok(Linkage::Dynamic)
    );
    let err = resolve(LinkMode::Dynamic, None, false, untouched).unwrap_err();
    assert!(err.contains("dynamically"), "{err}");
}

#[test]
fn upstream_linkage_binds_default_dependents() {
    // gfx went static (a static-only gfx, or a request on gfx alone): a
    // dependent must follow even though it has shared objects.
    assert_eq!(
        resolve(
            LinkMode::DynamicPreferred,
            Some(Linkage::Static),
            true,
            ready
        ),
        Ok(Linkage::Static)
    );
    // ...and a missing archive is then an error, not a second, shared copy
    // of gfx.
    let err = resolve(
        LinkMode::DynamicPreferred,
        Some(Linkage::Static),
        true,
        unavailable,
    )
    .unwrap_err();
    assert!(err.contains("optics-gfx-sys"), "{err}");
    assert!(err.contains("OPTICS_DYNAMIC=1"), "{err}");

    let err = resolve(
        LinkMode::DynamicPreferred,
        Some(Linkage::Dynamic),
        false,
        untouched,
    )
    .unwrap_err();
    assert!(err.contains("OPTICS_STATIC=1"), "{err}");
}

#[test]
fn explicit_mode_contradicting_upstream_is_rejected() {
    let err = resolve(LinkMode::Static, Some(Linkage::Dynamic), true, ready).unwrap_err();
    assert!(
        err.contains("TEST_SWITCH") && err.contains("optics-gfx-sys"),
        "{err}"
    );
    let err = resolve(LinkMode::Dynamic, Some(Linkage::Static), true, ready).unwrap_err();
    assert!(err.contains("already linked Optics static"), "{err}");
}

#[test]
fn consumer_archives_include_their_optics_dependencies() {
    assert!(is_native_component("client-host", "client_host"));
    assert!(is_native_component("client-host", "client_widget"));
    assert!(is_native_component("client-host", "optics_gfx"));
    assert!(!is_native_component("client-host", "wayland_client"));
    assert!(!is_native_component("client-host", "harfbuzz"));
}

#[test]
fn windows_dlls_follow_each_projects_abi_and_cargo_profile() {
    assert_eq!(component_version("client_host", "2.1.0"), "2.1.0");
    assert_eq!(
        component_version("optics_gfx", "2.1.0"),
        env!("CARGO_PKG_VERSION")
    );
    let dir = Path::new("target/x86_64-pc-windows-msvc/debug");
    for relative in ["build/client-sys-abc/out", "build/client-sys/abc/out"] {
        assert_eq!(profile_dir(&dir.join(relative)), Some(dir));
    }
}
