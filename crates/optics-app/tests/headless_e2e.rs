use std::cell::RefCell;
use std::rc::Rc;
use std::sync::Arc;
use std::sync::atomic::{AtomicU32, Ordering};

use optics_app::{Application, Config, HeadlessApp, HeadlessConfig};
use optics_ui::{A11yRole, Color, TextBuf, a11y_flags};
use optics_window::sys as wsys;

struct AppState {
    started: bool,
    stopped: bool,
    recorded_frames: u32,
    shortcut_hits: u32,
    clicks: u32,
    checked: bool,
    name: TextBuf,
}

impl AppState {
    fn new() -> Self {
        Self {
            started: false,
            stopped: false,
            recorded_frames: 0,
            shortcut_hits: 0,
            clicks: 0,
            checked: false,
            name: TextBuf::new(64, ""),
        }
    }
}

fn run_headless_e2e_scenario(headless: HeadlessConfig) {
    let state = Rc::new(RefCell::new(AppState::new()));
    let s_start = Rc::clone(&state);
    let s_stop = Rc::clone(&state);
    let s_record = Rc::clone(&state);
    let s_event = Rc::clone(&state);
    let s_build = Rc::clone(&state);

    let cfg = Config::new("Rust Headless E2E")
        .expect("valid title")
        .size(480, 320);

    {
        let mut app = match HeadlessApp::builder(cfg, headless)
            .on_start(move |host| {
                assert_eq!(
                    host.try_optics_gfx_device().is_some(),
                    headless.gpu,
                    "try_optics_gfx_device must match headless GPU mode"
                );
                s_start.borrow_mut().started = true;
                true
            })
            .on_stop(move |host| {
                assert_eq!(
                    host.try_optics_gfx_device().is_some(),
                    headless.gpu,
                    "try_optics_gfx_device in on_stop must match headless GPU mode"
                );
                s_stop.borrow_mut().stopped = true;
            })
            .on_record(move |mut host| {
                s_record.borrow_mut().recorded_frames += 1;
                let s = host.scale();
                let enc = host.encoder();
                enc.scale(s, s);
            })
            .on_event(move |ev| {
                if ev.type_ == wsys::optics_window_event_type::OPTICS_WINDOW_EVENT_KEY {
                    let kb = unsafe { ev.__bindgen_anon_1.keyboard };
                    if kb.pressed
                        && kb.key == ('s' as i32)
                        && (kb.mods & wsys::OPTICS_WINDOW_MOD_CTRL) != 0
                    {
                        s_event.borrow_mut().shortcut_hits += 1;
                        return false; // drop shortcut before UI fold
                    }
                }
                true
            })
            .start(move |f, _input| {
                let mut st = s_build.borrow_mut();
                f.column().gap(10.0).show(|f| {
                    f.label("Optics Rust Headless Test");
                    if f.button("Increment") {
                        st.clicks += 1;
                    }
                    let _ = f.checkbox("Dark Accent", &mut st.checked);
                    let _ = f
                        .field("user_name", &mut st.name)
                        .placeholder("Your Name")
                        .show();
                    if f.button("Quit Now") {
                        Application::quit();
                    }
                });
            }) {
            Ok(app) => app,
            Err(err) if headless.gpu && std::env::var_os("OPTICS_TEST_REQUIRE_GPU").is_none() => {
                eprintln!("skipping GPU headless E2E (no Vulkan device): {err}");
                return;
            }
            Err(err) => panic!("create headless app: {err}"),
        };

        assert!(
            state.borrow().started,
            "on_start must run before first frame"
        );
        assert!(
            state.borrow().recorded_frames >= 1,
            "on_record must execute"
        );
        assert!(app.frame_count() >= 1);
        assert!(app.last_presented());
        assert_eq!(app.pixel_size(), (480, 320));

        // 1. Semantic click on button
        app.click(A11yRole::Button, "Increment")
            .expect("click Increment");
        assert_eq!(state.borrow().clicks, 1);

        // 2. Semantic click on checkbox + visual pixel diff inside its bounds
        let before = app.read_pixels().expect("read pixels before toggle");
        let cb = app
            .click(A11yRole::Checkbox, "Dark Accent")
            .expect("click checkbox");
        assert!(state.borrow().checked, "checkbox should toggle on");
        let cb_after = app
            .find(A11yRole::Checkbox, "Dark Accent")
            .expect("find checkbox after toggle");
        assert_ne!(cb_after.flags & a11y_flags::CHECKED, 0);

        let after = app.read_pixels().expect("read pixels after toggle");
        let (pw, ph) = app.pixel_size();
        let diff = HeadlessApp::diff_rect(&before, &after, pw, ph, cb.bounds, app.scale());
        assert!(
            diff > 0,
            "toggling checkbox must visibly change rendered pixels inside {:?}",
            cb.bounds
        );

        // 3. Semantic text entry into textfield via type_into_role
        app.type_into_role(A11yRole::TextField, "Optics")
            .expect("type into text field");
        assert_eq!(state.borrow().name.as_str(), "Optics");

        // 4. Pre-fold ADR-0107 event interception drops Ctrl+S shortcut
        app.press_key('s' as i32, wsys::OPTICS_WINDOW_MOD_CTRL)
            .expect("press Ctrl+S");
        assert_eq!(state.borrow().shortcut_hits, 1);
        assert_eq!(
            state.borrow().name.as_str(),
            "Optics",
            "dropped Ctrl+S must not leak into focused text field"
        );

        // 5. Semantic focus + assistive-technology activate verb on Increment button
        app.focus(A11yRole::Button, "Increment")
            .expect("focus Increment");
        let focused = app
            .find(A11yRole::Button, "Increment")
            .expect("find focused button");
        assert_ne!(focused.flags & a11y_flags::FOCUSED, 0);

        app.activate(A11yRole::Button, "Increment")
            .expect("activate Increment");
        assert_eq!(state.borrow().clicks, 2);

        // 6. Cross-thread / main-thread post_to_main_thread drains cleanly on step
        let posted = Arc::new(AtomicU32::new(0));
        let posted_clone = Arc::clone(&posted);
        assert!(optics_window::post_to_main_thread(move || {
            posted_clone.fetch_add(7, Ordering::SeqCst);
        }));
        assert_eq!(posted.load(Ordering::SeqCst), 0);
        app.step(1.0 / 60.0).expect("step drains posted closure");
        assert_eq!(posted.load(Ordering::SeqCst), 7);

        // 7. Resize + HiDPI 2.0x physical backing verification (and reject invalid geometry/scale)
        assert!(app.resize(0, 100).is_err());
        assert!(app.resize(100, 0).is_err());
        assert!(app.set_scale(f32::NAN).is_err());
        assert!(app.set_scale(f32::INFINITY).is_err());
        assert!(app.set_scale(0.0).is_err());
        assert_eq!(app.scale(), 1.0);
        app.resize(600, 400).expect("resize");
        assert_eq!(app.pixel_size(), (600, 400));
        app.set_scale(2.0).expect("set HiDPI 2.0x");
        assert_eq!(app.pixel_size(), (1200, 800));
        let hidpi_pixels = app.read_pixels().expect("read HiDPI pixels");
        assert_eq!(hidpi_pixels.len(), 1200 * 800 * 4);

        // 8. Active application quit through button handler
        assert!(!app.is_closed());
        app.click(A11yRole::Button, "Quit Now")
            .expect("click Quit Now");
        assert!(
            app.is_closed(),
            "Application::quit() must mark headless session closed"
        );
    }

    assert!(state.borrow().stopped, "on_stop must run on Drop");
    check_display_scale(headless);
}

// A correctly sized framebuffer can still contain a doubly scaled scene.
// Check both independently recorded layers, including a live scale change.
fn check_display_scale(headless: HeadlessConfig) {
    let mut app = HeadlessApp::builder(
        Config::new("Display scale").unwrap().size(100, 100),
        headless.with_scale(1.5),
    )
    .on_record(|mut host| {
        let s = host.scale();
        let enc = host.encoder();
        enc.scale(s, s);
        enc.fill_rect(40., 40., 10., 10., optics_app::gfx::rgba(255, 0, 0, 255));
    })
    .start(|f, _| {
        f.column()
            .width(18.)
            .height(18.)
            .bg(Color::rgb(0, 255, 0))
            .empty();
    })
    .unwrap();
    for scale in [1.5, 2.0] {
        if app.scale() != scale {
            app.set_scale(scale).unwrap();
        }
        let (width, _) = app.pixel_size();
        let px = app.read_pixels().unwrap();
        let sample = |logical: f32| {
            let coord = (logical * scale) as usize;
            let offset = coord * (width as usize + 1) * 4;
            &px[offset..offset + 3]
        };
        assert_eq!(sample(16.), &[0, 255, 0], "UI interior at {scale}x");
        assert_ne!(sample(20.), &[0, 255, 0], "UI exterior at {scale}x");
        assert_eq!(sample(45.), &[255, 0, 0], "host interior at {scale}x");
        assert_ne!(sample(52.), &[255, 0, 0], "host exterior at {scale}x");
    }
}

#[test]
fn headless_app_e2e_cpu() {
    run_headless_e2e_scenario(HeadlessConfig::cpu());
}

#[test]
fn headless_app_e2e_gpu() {
    run_headless_e2e_scenario(HeadlessConfig::gpu());
}

#[test]
fn headless_app_concurrent_seams_and_request_close() {
    let seen_a = Rc::new(RefCell::new(0u32));
    let seen_b = Rc::new(RefCell::new(0u32));
    let sa = Rc::clone(&seen_a);
    let sb = Rc::clone(&seen_b);

    let mut app_a = HeadlessApp::builder(
        Config::new("Session A").expect("title").size(240, 160),
        HeadlessConfig::cpu(),
    )
    .on_event(move |_ev| {
        *sa.borrow_mut() += 1;
        true
    })
    .start(|f, _| {
        f.label("A");
    })
    .expect("create A");

    let mut app_b = HeadlessApp::builder(
        Config::new("Session B").expect("title").size(240, 160),
        HeadlessConfig::cpu(),
    )
    .on_event(move |_ev| {
        *sb.borrow_mut() += 1;
        true
    })
    .start(|f, _| {
        f.label("B");
    })
    .expect("create B");

    app_a.press_key('x' as i32, 0).expect("key A");
    assert_eq!(*seen_a.borrow(), 2);
    assert_eq!(*seen_b.borrow(), 0);

    app_b.request_close().expect("close B");
    assert!(app_b.is_closed());
    assert!(!app_a.is_closed());
    drop(app_b);

    // Dropping B must not clear A's event seam.
    app_a.press_key('y' as i32, 0).expect("key A after drop B");
    assert_eq!(*seen_a.borrow(), 4);
}

#[test]
#[should_panic(expected = "build panic must propagate")]
fn headless_app_propagates_callback_panics_cleanly() {
    let cfg = Config::new("Panic Propagation")
        .expect("title")
        .size(200, 120);
    let _ = HeadlessApp::new(cfg, HeadlessConfig::cpu(), |_f, _| {
        panic!("build panic must propagate");
    });
}

#[test]
fn headless_app_delivers_semantic_feedback_events() {
    use optics_app::{FeedbackEvent, FeedbackKind};
    use optics_ui::A11yRole;

    let log: Rc<RefCell<Vec<FeedbackEvent>>> = Rc::new(RefCell::new(Vec::new()));
    let log_cb = Rc::clone(&log);
    let checked = Rc::new(RefCell::new(false));
    let checked_b = Rc::clone(&checked);

    let mut app = HeadlessApp::builder(
        Config::new("Feedback E2E").expect("title").size(320, 200),
        HeadlessConfig::cpu(),
    )
    .on_feedback(move |ev| {
        log_cb.borrow_mut().push(ev);
    })
    .start(move |f, _| {
        if f.button("Play") {
            f.emit_feedback(FeedbackEvent::custom(77, 0.5));
        }
        let mut on = *checked_b.borrow();
        let _ = f.checkbox("Mute", &mut on);
        *checked_b.borrow_mut() = on;
    })
    .expect("create feedback headless app");

    log.borrow_mut().clear();

    // Clicking "Play" delivers HoverEnter, Press, Click (Role::Button), and Custom(77, 0.5).
    app.click(A11yRole::Button, "Play").expect("click Play");
    {
        let evs = log.borrow();
        assert!(
            evs.iter()
                .any(|e| e.kind == FeedbackKind::Click && e.role == A11yRole::Button),
            "expected Click on Button, got {evs:?}"
        );
        assert!(
            evs.iter().any(|e| e.kind == FeedbackKind::Custom
                && e.tag == 77
                && (e.value - 0.5).abs() < 1e-5),
            "expected Custom(77, 0.5), got {evs:?}"
        );
    }

    log.borrow_mut().clear();

    // Clicking "Mute" upgrades Click -> ToggleOn (never double-firing Click).
    app.click(A11yRole::Checkbox, "Mute").expect("click Mute");
    {
        let evs = log.borrow();
        assert!(
            evs.iter()
                .any(|e| e.kind == FeedbackKind::ToggleOn && e.role == A11yRole::Checkbox),
            "expected ToggleOn on Checkbox, got {evs:?}"
        );
        assert!(
            !evs.iter().any(|e| e.kind == FeedbackKind::Click),
            "checkbox toggle must not double-fire Click, got {evs:?}"
        );
    }
}

#[test]
fn headless_app_delivers_live_region_announcements() {
    use optics_app::AnnouncementPriority;

    let announcements: Rc<RefCell<Vec<(String, AnnouncementPriority)>>> =
        Rc::new(RefCell::new(Vec::new()));
    let ann_cb = Rc::clone(&announcements);

    let mut app = HeadlessApp::builder(
        Config::new("Announce E2E").expect("title").size(320, 200),
        HeadlessConfig::cpu(),
    )
    .on_announce(move |text, priority| {
        ann_cb.borrow_mut().push((text.to_owned(), priority));
    })
    .start(|f, _| {
        if f.button("Save") {
            f.announce("Saved document", AnnouncementPriority::Polite);
            f.announce("Sync error", AnnouncementPriority::Assertive);
        }
    })
    .expect("create announce headless app");

    assert!(announcements.borrow().is_empty());
    app.click(A11yRole::Button, "Save").expect("click Save");
    let got = announcements.borrow();
    assert_eq!(
        got.as_slice(),
        &[
            ("Saved document".to_owned(), AnnouncementPriority::Polite),
            ("Sync error".to_owned(), AnnouncementPriority::Assertive),
        ]
    );
}
