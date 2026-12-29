use super::*;

#[test]
fn version_string_matches_buildtime_macros() {
    // Detect bindings built against a different liboptics_window version.
    let runtime = version();
    assert!(
        runtime.split('.').count() == 3,
        "malformed version: {runtime}"
    );
    assert!(
        runtime
            .split('.')
            .all(|p| !p.is_empty() && p.chars().all(|c| c.is_ascii_digit()))
    );
    assert_eq!(runtime, env!("CARGO_PKG_VERSION"));
}

#[test]
fn backend_name_is_a_documented_spelling() {
    let name = backend_name();
    assert!(
        ["wayland", "win32", "cocoa", "none"].contains(&name),
        "unexpected backend name: {name}"
    );
}

#[test]
fn capability_answers_match_backend() {
    // Capability, not platform, must drive UI. These invariants are
    // the ones the C table pins (capability.c); mirror them here so a
    // drifted table fails a Rust test too.
    match backend_name() {
        "wayland" => {
            assert!(supports(Capability::PrimarySelection));
            assert!(supports(Capability::Tablet));
            assert!(supports(Capability::FractionalScale));
            assert!(supports(Capability::WindowControl));
            assert!(supports(Capability::DropTarget));
            assert!(supports(Capability::DragSource));
            assert!(supports(Capability::ActivationToken));
        }
        "win32" => {
            assert!(!supports(Capability::PrimarySelection));
            assert!(supports(Capability::FractionalScale));
            assert!(supports(Capability::Decorations));
            assert!(supports(Capability::A11y));
            assert!(supports(Capability::DropTarget));
            assert!(supports(Capability::DragSource));
            assert!(!supports(Capability::ActivationToken));
        }
        "cocoa" => {
            assert!(!supports(Capability::PrimarySelection));
            assert!(supports(Capability::A11y));
            assert!(supports(Capability::Decorations));
            assert!(supports(Capability::DropTarget));
            assert!(supports(Capability::DragSource));
            assert!(!supports(Capability::ActivationToken));
        }
        _ => {
            assert!(!supports(Capability::WindowControl));
            assert!(!supports(Capability::FileDialog));
            assert!(!supports(Capability::DropTarget));
            assert!(!supports(Capability::DragSource));
            assert!(!supports(Capability::ActivationToken));
        }
    }
}

#[test]
fn pick_error_codes_are_the_documented_sentinels() {
    // The C contract fixes these ABI values; a renumbered enum here
    // would silently mis-classify every picker failure.
    assert_eq!(sys::OPTICS_WINDOW_PICK_CANCELLED, -1);
    assert_eq!(sys::OPTICS_WINDOW_PICK_UNAVAILABLE, -2);
    assert_eq!(sys::OPTICS_WINDOW_PICK_TRUNCATED, -3);
}

#[test]
fn dnd_calls_without_an_active_app_are_safe() {
    assert!(!dnd::is_active());
    dnd::cancel();
    assert!(dnd::start_drag("hello", dnd::DndAction::COPY).is_err());
}

#[test]
fn only_a_windowed_client_frame_needs_host_controls() {
    for decoration in [
        DecorationMode::None,
        DecorationMode::Native,
        DecorationMode::Client,
    ] {
        let mut state = WindowState {
            decoration,
            ..WindowState::default()
        };
        assert_eq!(
            state.needs_client_frame(),
            decoration == DecorationMode::Client
        );
        state.maximized = true;
        assert_eq!(
            state.needs_client_frame(),
            decoration == DecorationMode::Client
        );
        state.fullscreen = true;
        assert!(!state.needs_client_frame());
    }
}

#[test]
fn window_calls_without_an_active_app_are_safe_noops() {
    // Thread-affine but inert outside a run loop — the documented
    // degradation. Calling them must not crash.
    window_close();
    window_start_move();
    window_start_resize(ResizeEdge::BottomRight);
    assert_eq!(window_state(), WindowState::default());
    window_minimize();
    window_restore();
    window_fullscreen();
    window_windowed();
    window_focus();
    window_set_min_size(200, 100);
    window_set_max_size(4096, 4096);
    assert_eq!(window_get_geometry(), None);
    assert_eq!(window_create_activation_token(None), None);
}

#[test]
fn post_to_main_thread_without_a_loop_reports_failure() {
    // No run loop in a unit test: the documented -1 path. This must
    // return false (and not block, crash, or leak the closure).
    let called = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false));
    let flag = called.clone();
    let ok = post_to_main_thread(move || {
        flag.store(true, std::sync::atomic::Ordering::SeqCst);
    });
    assert!(!ok, "expected false with no active run loop");
    assert!(!called.load(std::sync::atomic::Ordering::SeqCst));
    assert_eq!(
        std::sync::Arc::strong_count(&called),
        1,
        "rejected closure must be dropped without leaking"
    );
}

#[test]
#[ignore = "spawns interactive host file dialog; run with --ignored in an interactive session"]
fn pick_save_path_interactive_smoke() {
    let _ = pick_save_path(Some("t"), Some("out.txt"));
}

#[test]
fn pick_save_path_null_buffer_rejects_without_portal() {
    // Pickers reject NULL buffers / zero capacity before contacting the
    // portal (matching the C contract in libs/window/tests/test_app_api.c).
    // A valid buffer in an active desktop session would pop up a live picker.
    let opts = sys::optics_window_file_dialog_opts {
        title: std::ptr::null(),
        ..Default::default()
    };
    let rc = unsafe { sys::optics_window_pick_save_path(&opts) };
    assert_eq!(rc, sys::OPTICS_WINDOW_PICK_UNAVAILABLE);
}

#[test]
fn watch_error_display() {
    assert_eq!(
        WatchError::Unavailable.to_string(),
        "live theme watching unavailable on this platform/host"
    );
}

#[test]
fn color_scheme_from_sys_roundtrip() {
    use sys::optics_window_color_scheme::*;
    assert_eq!(
        ColorScheme::from(OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE),
        ColorScheme::NoPreference
    );
    assert_eq!(
        ColorScheme::from(OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK),
        ColorScheme::PreferDark
    );
    assert_eq!(
        ColorScheme::from(OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT),
        ColorScheme::PreferLight
    );
}

#[test]
fn cursor_images_need_a_window_on_the_calling_thread() {
    let pixel: &[u8] = &[0, 0, 0, 255];
    for variants in [&[][..], &[pixel][..], &[pixel; 5][..]] {
        assert!(!set_cursor_image(Cursor::Text, (1, 1), (0, 0), variants));
        assert!(CustomCursor::new((1, 1), (0, 0), variants).is_none());
    }
    assert!(!reset_cursor_image(Cursor::Text));
}

#[test]
fn color_scheme_derives_eq() {
    assert_eq!(ColorScheme::PreferDark, ColorScheme::PreferDark);
    assert_ne!(ColorScheme::PreferDark, ColorScheme::PreferLight);
}

#[test]
fn version_is_nonempty_numeric() {
    let v = version();
    assert!(!v.is_empty());
    assert!(v.chars().next().unwrap().is_ascii_digit());
}

#[test]
fn query_color_scheme_returns_valid_discriminant() {
    // Headless Linux uses PreferDark when gsettings is unavailable.
    let s = query_system_color_scheme();
    assert!(matches!(
        s,
        ColorScheme::NoPreference | ColorScheme::PreferDark | ColorScheme::PreferLight
    ));
}

#[test]
fn system_prefers_dark_is_consistent_with_query() {
    let dark = system_prefers_dark();
    let scheme = query_system_color_scheme();
    assert_eq!(
        dark,
        matches!(scheme, ColorScheme::PreferDark | ColorScheme::NoPreference)
    );
}

#[test]
fn now_ns_is_monotonic_and_positive() {
    let t0 = now_ns();
    let t1 = now_ns();
    assert!(t0 > 0, "expected positive monotonic timestamp, got {t0}");
    assert!(t1 >= t0, "monotonic clock went backwards: {t1} < {t0}");
}

#[test]
fn a11y_prefs_query_and_roundtrip() {
    let prefs = query_a11y_prefs();
    assert!(
        prefs.text_scale.is_finite() && prefs.text_scale > 0.0,
        "text_scale must be finite positive, got {}",
        prefs.text_scale
    );
    let raw = prefs.to_raw();
    assert_eq!(A11yPrefs::from(raw), prefs);
    assert_eq!(
        A11yPrefs::default(),
        A11yPrefs {
            reduced_motion: false,
            high_contrast: false,
            text_scale: 1.0,
        }
    );
    stop_a11y_prefs_watcher();
}
