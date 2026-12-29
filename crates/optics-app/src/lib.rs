//! Safe Rust bindings to **app** — the application shell that runs a
//! UI in a native window.
//!
//! window owns the window, GPU device and event loop; ui is the UI engine;
//! app binds the two. Each frame it runs two host callbacks:
//!
//! 1. **build** ([`Frame`] + [`Input`]) — inside an open `optics_ui_begin/end`
//!    pair. The host builds its chrome (immediate-mode ui widgets) and
//!    reads the per-frame [`Input`] snapshot to drive anything ui itself
//!    does not own.
//! 2. **record** ([`RecordHost`]) — on the UI thread, before the frame is
//!    submitted. The host records canvas content into an immutable display
//!    list; it is composited under the chrome. Use it for surfaces ui
//!    cannot describe (a document canvas, an image, a custom render path).
//!
//! ```no_run
//! use optics_app::{Application, Config};
//!
//! Application::builder(Config::new("Demo").unwrap())
//!     .on_record(|_host| { /* record document surface */ })
//!     .run(|_frame, _input| { /* build chrome */ })
//!     .unwrap();
//! ```
//!
//! Window control, cursors, dialogs and the colour-scheme query live in the
//! re-exported [`window`] crate; the UI toolkit lives in [`ui`] (with the
//! signature types [`Frame`], [`Input`], [`Ui`], and [`CursorHint`] also
//! re-exported at the crate root); and canvas recording types live in [`gfx`].

#![deny(rust_2018_idioms)]

use std::ffi::CString;

/// Raw-bindings escape hatch (see the `gfx` crate's note). Kept `pub`
/// deliberately as the one documented unsafe escape hatch.
pub use optics_app_sys as sys;

/// The 2D vector canvas and Vulkan rendering foundation (`RecordHost::encoder`).
pub use optics_gfx as gfx;

/// The immediate-mode UI toolkit driven inside each frame.
pub use optics_ui as ui;

/// The platform shell this crate runs on: window, cursor, dialogs, pacing.
pub use optics_window as window;

/// UI types that appear directly in `optics-app` function signatures.
pub use optics_ui::{
    AnnouncementPriority, CursorHint, FeedbackEvent, FeedbackKind, Frame, Input, Ui,
};

/// Library version string returned by `liboptics_app`.
#[must_use]
pub fn version() -> &'static str {
    // SAFETY: optics_app_version_string returns a static NUL-terminated string.
    unsafe {
        std::ffi::CStr::from_ptr(sys::optics_app_version_string())
            .to_str()
            .unwrap_or("?")
    }
}

/// Packed `(major << 16) | (minor << 8) | patch` version integer.
#[must_use]
pub fn version_number() -> u32 {
    // SAFETY: pure query.
    unsafe { sys::optics_app_version_number() }
}

/// Returns `true` when the linked `liboptics_app` is at least `major.minor.patch`.
#[must_use]
pub fn version_check(major: u32, minor: u32, patch: u32) -> bool {
    // SAFETY: pure query; the C signature takes int32s.
    unsafe { sys::optics_app_version_check(major as i32, minor as i32, patch as i32) }
}

pub mod headless;
pub use headless::{HeadlessApp, HeadlessAppBuilder, HeadlessConfig, HeadlessError};

/// Borrowed handles passed to [`Application::run_with_record`] for decoupled host canvas recording (ADR-0127).
///
/// The lifetime `'a` binds this handle to the `on_record` invocation so the
/// borrowed encoder cannot escape the callback or be finished directly.
pub struct RecordHost<'a> {
    encoder: optics_gfx::Encoder,
    scale: f32,
    _scope: std::marker::PhantomData<&'a mut ()>,
}

impl RecordHost<'_> {
    pub(crate) unsafe fn from_raw(encoder: *mut sys::optics_gfx_encoder, scale: f32) -> Self {
        // SAFETY: window handed us a live `optics_gfx_encoder*` for the duration of the record callback.
        Self {
            encoder: unsafe { optics_gfx::Encoder::borrow_raw(encoder) },
            scale,
            _scope: std::marker::PhantomData,
        }
    }

    /// Borrowed encoder command recorder for this frame.
    ///
    /// The returned `&mut Encoder` cannot escape the callback or be finished:
    /// ```compile_fail
    /// use optics_app::{Application, Config};
    /// let _ = Application::builder(Config::new("Demo").unwrap())
    ///     .on_record(|mut host| { let _ = host.encoder().finish(); })
    ///     .run(|_, _| {});
    /// ```
    pub fn encoder(&mut self) -> &mut optics_gfx::Encoder {
        &mut self.encoder
    }

    /// Current display scale factor.
    pub fn scale(&self) -> f32 {
        self.scale
    }
}

/// A scoped view over the raw pointers window hands to the optional start
/// callback: the ui context and the gfx device window owns for this app.
/// The callback runs once — after window has created its device, canvas and
/// ui context, before the first frame — which makes it the right place to
/// set up device-dependent resources (text shapers, image uploads) without
/// installing a per-frame record callback: a start hook costs nothing per
/// frame and does not defeat the backend's idle frame-skip. The lifetime `'a`
/// prevents borrowed handles from escaping the callback.
pub struct StartHost<'a> {
    ui: Ui,
    device: Option<optics_gfx::Device>,
    _scope: std::marker::PhantomData<&'a mut ()>,
}

impl StartHost<'_> {
    pub(crate) unsafe fn from_raw(
        ui: *mut sys::optics_ui,
        device: *mut sys::optics_gfx_device,
    ) -> Self {
        // SAFETY: window handed us live typed pointers for the callback's duration.
        Self {
            ui: unsafe { Ui::borrow_raw(ui) },
            device: if device.is_null() {
                None
            } else {
                Some(unsafe { optics_gfx::Device::borrow_raw(device) })
            },
            _scope: std::marker::PhantomData,
        }
    }

    /// Exclusive mutable borrow of the live [`Ui`] context for the duration of
    /// this lifecycle callback.
    pub fn ui(&mut self) -> &mut Ui {
        &mut self.ui
    }

    /// Borrow the `optics_gfx::Device` window owns, or `None` when running in
    /// CPU-only headless mode (`HeadlessConfig::cpu()`).
    #[must_use]
    pub fn try_optics_gfx_device(&self) -> Option<&optics_gfx::Device> {
        self.device.as_ref()
    }

    /// Borrow the `optics_gfx::Device` window owns — never open a second
    /// device in the same process.
    ///
    /// # Panics
    ///
    /// Panics if called in CPU-only headless mode (`HeadlessConfig::cpu()`),
    /// where no GPU device exists. Use [`Self::try_optics_gfx_device`] when a
    /// callback may run on CPU headless sessions.
    pub fn optics_gfx_device(&self) -> &optics_gfx::Device {
        self.try_optics_gfx_device().expect(
            "StartHost::optics_gfx_device called without a GPU device (CPU headless mode); use try_optics_gfx_device()",
        )
    }
}

/// The handle window hands to the optional `stop` callback: the same borrows
/// as [`StartHost`], live one last time after the frame loop and before
/// window tears down ui, gfx, and the device (ADR-0045). This is where
/// hosts release every device-backed resource created from
/// [`StartHost::optics_gfx_device`].
pub type StopHost<'a> = StartHost<'a>;

/// Errors returned by [`Application::run`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RunError {
    /// The platform returned a non-zero exit code.
    Platform(i32),
    /// The config contained a NULL byte in the title.
    BadTitle,
    /// The config contained a NULL byte in the desktop application ID.
    BadAppId,
}

impl std::fmt::Display for RunError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            RunError::Platform(rc) => write!(f, "optics_app_run exited with code {rc}"),
            RunError::BadTitle => write!(f, "window title contains an interior NUL byte"),
            RunError::BadAppId => write!(f, "application ID contains an interior NUL byte"),
        }
    }
}

impl std::error::Error for RunError {}

/// Runtime DevTools activation policy (ADR-0195).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum DevtoolsMode {
    /// Disabled (default).
    #[default]
    Off,
    /// Enabled when `OPTICS_DEVTOOLS=1` or `OPTICS_DEVTOOLS=open`.
    Env,
    /// Toggle shortcut (`Ctrl+Shift+I` under the PC key convention, `Cmd+Option+I`
    /// under Mac, see [`Config::key_convention`]) active immediately.
    On,
}

/// Application configuration handed to [`Application::run`].
pub struct Config {
    title: CString,
    app_id: CString,
    width: i32,
    height: i32,
    dark: bool,
    log_raw: bool,
    no_clear: bool,
    client_side_decorations: bool,
    devtools: DevtoolsMode,
    key_convention: Option<ui::KeyConvention>,
}

impl Config {
    /// A default-sized window with the given title that follows the system
    /// colour scheme.
    pub fn new(title: impl Into<String>) -> Result<Config, RunError> {
        let title = CString::new(title.into()).map_err(|_| RunError::BadTitle)?;
        Ok(Config {
            title,
            app_id: CString::new("org.optics.app").expect("static app ID is valid"),
            width: 960,
            height: 640,
            dark: false,
            log_raw: false,
            no_clear: false,
            client_side_decorations: false,
            devtools: DevtoolsMode::Off,
            key_convention: None,
        })
    }

    /// Set the stable desktop application ID used by Wayland compositors
    /// for window grouping, launcher matching, and icon lookup.
    pub fn app_id(mut self, app_id: impl Into<String>) -> Result<Self, RunError> {
        self.app_id = CString::new(app_id.into()).map_err(|_| RunError::BadAppId)?;
        Ok(self)
    }

    /// Set the initial window size (logical pixels).
    pub fn size(mut self, width: i32, height: i32) -> Self {
        self.width = width;
        self.height = height;
        self
    }

    /// Keep window controls in the application's layout on Wayland.
    /// This opts out of server decoration negotiation for this window.
    /// Other platforms retain their native frames.
    pub fn client_side_decorations(mut self) -> Self {
        self.client_side_decorations = true;
        self
    }

    /// Force the dark theme instead of following the system preference.
    pub fn force_dark(mut self) -> Self {
        self.dark = true;
        self
    }

    /// Log raw platform input events to stderr (debugging).
    pub fn log_raw(mut self) -> Self {
        self.log_raw = true;
        self
    }

    /// Skip the per-frame background clear so content rendered in a pre-canvas
    /// `prepare` pass or full-bleed host canvas is preserved.
    pub fn no_clear(mut self) -> Self {
        self.no_clear = true;
        self
    }

    /// Configure runtime in-process DevTools (ADR-0195). Off by default;
    /// release builds compile DevTools out completely.
    pub fn devtools(mut self, mode: DevtoolsMode) -> Self {
        self.devtools = mode;
        self
    }

    /// Force a text-editing key convention (ADR-0202) instead of the
    /// platform's own. It also selects the DevTools toggle chord.
    pub fn key_convention(mut self, convention: ui::KeyConvention) -> Self {
        self.key_convention = Some(convention);
        self
    }
}

/// `None` is the platform's own convention (`OPTICS_UI_KEYS_NATIVE`).
fn key_convention_raw(convention: Option<ui::KeyConvention>) -> sys::optics_ui_key_convention {
    match convention {
        None => sys::optics_ui_key_convention::OPTICS_UI_KEYS_NATIVE,
        Some(ui::KeyConvention::Pc) => sys::optics_ui_key_convention::OPTICS_UI_KEYS_PC,
        Some(ui::KeyConvention::Mac) => sys::optics_ui_key_convention::OPTICS_UI_KEYS_MAC,
    }
}

/// The application entry point.
///
/// Wraps `optics_app_run`. `build` runs once per frame inside an open
/// `optics_ui_begin/end` pair, with `input` being the same [`Input`] snapshot
/// ui is consuming this frame. `record` (if `Some`) records host canvas
/// content into an immutable display list before the frame is submitted, so
/// it lands under the chrome. Blocks the calling thread until the window is
/// closed.
pub struct Application;

/// Fluent lifecycle builder for [`Application`], avoiding combinatorial
/// `run_with_*` methods and `None::<fn(RecordHost)>` turbofish noise.
///
/// The four optional closures mirror the C `optics_app_opts` hooks in the
/// same order as the pre-fold event seam (`on_event`), resource setup
/// (`on_start`), per-frame build, host canvas recording (`on_record`), and
/// teardown (`on_stop`). A closure returning `false` from `on_event` drops
/// the event before ui folds it into the frame input (ADR-0107); this is the
/// only place a host can claim a global shortcut before a focused text field
/// sees it.
pub struct AppBuilder<
    S = fn(StartHost<'_>) -> bool,
    T = fn(StopHost<'_>),
    R = fn(RecordHost<'_>),
    E = fn(&mut window::sys::optics_window_event) -> bool,
    F = fn(FeedbackEvent),
    A = fn(&str, AnnouncementPriority),
> {
    config: Config,
    start: Option<S>,
    stop: Option<T>,
    record: Option<R>,
    event: Option<E>,
    feedback: Option<F>,
    announce: Option<A>,
}

impl AppBuilder {
    pub fn new(config: Config) -> Self {
        Self {
            config,
            start: None,
            stop: None,
            record: None,
            event: None,
            feedback: None,
            announce: None,
        }
    }
}

impl<S, T, R, E, F, A> AppBuilder<S, T, R, E, F, A> {
    pub fn on_start<S2>(self, start: S2) -> AppBuilder<S2, T, R, E, F, A>
    where
        S2: FnMut(StartHost<'_>) -> bool,
    {
        AppBuilder {
            config: self.config,
            start: Some(start),
            stop: self.stop,
            record: self.record,
            event: self.event,
            feedback: self.feedback,
            announce: self.announce,
        }
    }

    pub fn on_stop<T2>(self, stop: T2) -> AppBuilder<S, T2, R, E, F, A>
    where
        T2: FnMut(StopHost<'_>),
    {
        AppBuilder {
            config: self.config,
            start: self.start,
            stop: Some(stop),
            record: self.record,
            event: self.event,
            feedback: self.feedback,
            announce: self.announce,
        }
    }

    pub fn on_record<R2>(self, record: R2) -> AppBuilder<S, T, R2, E, F, A>
    where
        R2: FnMut(RecordHost<'_>),
    {
        AppBuilder {
            config: self.config,
            start: self.start,
            stop: self.stop,
            record: Some(record),
            event: self.event,
            feedback: self.feedback,
            announce: self.announce,
        }
    }

    /// Install a pre-fold event interception hook (ADR-0107), symmetric with
    /// [`crate::HeadlessAppBuilder::on_event`]. Return `true` to pass the
    /// event to the UI fold, or `false` to drop it. Undroppable events
    /// (`OPTICS_WINDOW_EVENT_F_UNDROPPABLE`) are still observed by the
    /// callback but window ignores a drop for them.
    pub fn on_event<E2>(self, event: E2) -> AppBuilder<S, T, R, E2, F, A>
    where
        E2: FnMut(&mut window::sys::optics_window_event) -> bool,
    {
        AppBuilder {
            config: self.config,
            start: self.start,
            stop: self.stop,
            record: self.record,
            event: Some(event),
            feedback: self.feedback,
            announce: self.announce,
        }
    }

    /// Install a semantic interaction feedback sink (ADR-0213), called once per
    /// drained UI interaction cue after each frame build (click, toggle, hover
    /// enter, focus move, value change, submit, disabled rejection, or custom).
    pub fn on_feedback<F2>(self, feedback: F2) -> AppBuilder<S, T, R, E, F2, A>
    where
        F2: FnMut(FeedbackEvent),
    {
        AppBuilder {
            config: self.config,
            start: self.start,
            stop: self.stop,
            record: self.record,
            event: self.event,
            feedback: Some(feedback),
            announce: self.announce,
        }
    }

    /// Install a live-region announcement sink (ADR-0191), called once per
    /// drained UI announcement after each frame build.
    pub fn on_announce<A2>(self, announce: A2) -> AppBuilder<S, T, R, E, F, A2>
    where
        A2: FnMut(&str, AnnouncementPriority),
    {
        AppBuilder {
            config: self.config,
            start: self.start,
            stop: self.stop,
            record: self.record,
            event: self.event,
            feedback: self.feedback,
            announce: Some(announce),
        }
    }

    pub fn run<B>(self, build: B) -> Result<(), RunError>
    where
        B: FnMut(&mut Frame<'_>, &Input),
        S: FnMut(StartHost<'_>) -> bool,
        T: FnMut(StopHost<'_>),
        R: FnMut(RecordHost<'_>),
        E: FnMut(&mut window::sys::optics_window_event) -> bool,
        F: FnMut(FeedbackEvent),
        A: FnMut(&str, AnnouncementPriority),
    {
        Application::run_impl(
            self.config,
            self.start,
            self.stop,
            build,
            self.record,
            self.event,
            self.feedback,
            self.announce,
        )
    }
}

impl Application {
    /// Start a fluent [`AppBuilder`] for lifecycle hooks (`on_start`, `on_stop`,
    /// optional `on_record`).
    pub fn builder(config: Config) -> AppBuilder {
        AppBuilder::new(config)
    }
    /// Run the application until the user closes the window. Blocks the
    /// calling thread; callbacks run on it. See [`Config`] for the setup
    /// surface and the crate docs for the callback model.
    pub fn run<B>(config: Config, build: B) -> Result<(), RunError>
    where
        B: FnMut(&mut Frame<'_>, &Input),
    {
        Self::run_impl(
            config,
            None::<fn(StartHost<'_>) -> bool>,
            None::<fn(StopHost<'_>)>,
            build,
            None::<fn(RecordHost<'_>)>,
            None::<fn(&mut window::sys::optics_window_event) -> bool>,
            None::<fn(FeedbackEvent)>,
            None::<fn(&str, AnnouncementPriority)>,
        )
    }

    /// Like [`Application::run`], plus a one-shot `start` callback that window
    /// invokes after its device/canvas/ui setup and before the first frame
    /// (see [`StartHost`]). The callback returning `false` aborts the run.
    pub fn run_with_start<B, S>(config: Config, start: S, build: B) -> Result<(), RunError>
    where
        B: FnMut(&mut Frame<'_>, &Input),
        S: FnMut(StartHost<'_>) -> bool,
    {
        Self::run_impl(
            config,
            Some(start),
            None::<fn(StopHost<'_>)>,
            build,
            None::<fn(RecordHost<'_>)>,
            None::<fn(&mut window::sys::optics_window_event) -> bool>,
            None::<fn(FeedbackEvent)>,
            None::<fn(&str, AnnouncementPriority)>,
        )
    }

    /// The full lifecycle form (ADR-0045): `start` runs after window's
    /// device/canvas/ui setup and before the first frame (returning
    /// `false` aborts the run); `stop` runs after the frame loop and before
    /// window destroys the device, giving hosts a deterministic point to
    /// release device-backed resources. `record` is the optional host canvas
    /// recorder. Either may be `None`.
    pub fn run_with_lifecycle<B, S, T, R>(
        config: Config,
        start: Option<S>,
        stop: Option<T>,
        build: B,
        record: Option<R>,
    ) -> Result<(), RunError>
    where
        B: FnMut(&mut Frame<'_>, &Input),
        S: FnMut(StartHost<'_>) -> bool,
        T: FnMut(StopHost<'_>),
        R: FnMut(RecordHost<'_>),
    {
        Self::run_impl(
            config,
            start,
            stop,
            build,
            record,
            None::<fn(&mut window::sys::optics_window_event) -> bool>,
            None::<fn(FeedbackEvent)>,
            None::<fn(&str, AnnouncementPriority)>,
        )
    }

    /// Run an application with a host canvas recorder (ADR-0127).
    ///
    /// The `record` closure records vector drawing into a CPU-bound
    /// [`optics_gfx::Encoder`]. The resulting immutable display list is submitted
    /// by the same presentation pipeline as ui chrome, on every backend.
    pub fn run_with_record<B, R>(
        config: Config,
        build: B,
        record: Option<R>,
    ) -> Result<(), RunError>
    where
        B: FnMut(&mut Frame<'_>, &Input),
        R: FnMut(RecordHost<'_>),
    {
        Self::run_impl(
            config,
            None::<fn(StartHost<'_>) -> bool>,
            None::<fn(StopHost<'_>)>,
            build,
            record,
            None::<fn(&mut window::sys::optics_window_event) -> bool>,
            None::<fn(FeedbackEvent)>,
            None::<fn(&str, AnnouncementPriority)>,
        )
    }

    #[allow(clippy::too_many_arguments)]
    fn run_impl<B, S, T, R, E, F, A>(
        config: Config,
        start: Option<S>,
        stop: Option<T>,
        build: B,
        record: Option<R>,
        event: Option<E>,
        feedback: Option<F>,
        announce: Option<A>,
    ) -> Result<(), RunError>
    where
        B: FnMut(&mut Frame<'_>, &Input),
        S: FnMut(StartHost<'_>) -> bool,
        T: FnMut(StopHost<'_>),
        R: FnMut(RecordHost<'_>),
        E: FnMut(&mut window::sys::optics_window_event) -> bool,
        F: FnMut(FeedbackEvent),
        A: FnMut(&str, AnnouncementPriority),
    {
        let build_box: Box<B> = Box::new(build);
        let start_box: Option<Box<S>> = start.map(Box::new);
        let stop_box: Option<Box<T>> = stop.map(Box::new);
        let record_box: Option<Box<R>> = record.map(Box::new);
        let event_box: Option<Box<E>> = event.map(Box::new);
        let feedback_box: Option<Box<F>> = feedback.map(Box::new);
        let announce_box: Option<Box<A>> = announce.map(Box::new);

        let mut run_state = RunState {
            build: build_box,
            start: start_box,
            stop: stop_box,
            record: record_box,
            event: event_box,
            feedback: feedback_box,
            announce: announce_box,
            panic: None,
        };

        extern "C" fn event_trampoline<B, S, T, R, E, F, A>(
            ev: *mut window::sys::optics_window_event,
            user: *mut std::os::raw::c_void,
        ) -> window::sys::optics_window_event_disposition
        where
            B: FnMut(&mut Frame<'_>, &Input),
            S: FnMut(StartHost<'_>) -> bool,
            T: FnMut(StopHost<'_>),
            R: FnMut(RecordHost<'_>),
            E: FnMut(&mut window::sys::optics_window_event) -> bool,
            F: FnMut(FeedbackEvent),
            A: FnMut(&str, AnnouncementPriority),
        {
            use window::sys::optics_window_event_disposition::{
                OPTICS_WINDOW_EVENT_DROP, OPTICS_WINDOW_EVENT_PASS,
            };
            if ev.is_null() || user.is_null() {
                return OPTICS_WINDOW_EVENT_PASS;
            }
            let run = unsafe { &mut *(user as *mut RunState<B, S, T, R, E, F, A>) };
            if run.panic.is_some() {
                return OPTICS_WINDOW_EVENT_DROP;
            }
            let pass = match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                match run.event.as_mut() {
                    // SAFETY: window hands us a live event for the duration of the callback.
                    Some(filter) => filter(unsafe { &mut *ev }),
                    None => true,
                }
            })) {
                Ok(pass) => pass,
                Err(payload) => {
                    run.panic = Some(payload);
                    unsafe { sys::optics_app_quit() };
                    false
                }
            };
            if pass {
                OPTICS_WINDOW_EVENT_PASS
            } else {
                OPTICS_WINDOW_EVENT_DROP
            }
        }

        extern "C" fn build_trampoline<B, S, T, R, E, F, A>(
            ui: *mut sys::optics_ui,
            in_: *const sys::optics_ui_input,
            user: *mut std::os::raw::c_void,
        ) where
            B: FnMut(&mut Frame<'_>, &Input),
            S: FnMut(StartHost<'_>) -> bool,
            T: FnMut(StopHost<'_>),
            R: FnMut(RecordHost<'_>),
            E: FnMut(&mut window::sys::optics_window_event) -> bool,
            F: FnMut(FeedbackEvent),
            A: FnMut(&str, AnnouncementPriority),
        {
            let run = unsafe { &mut *(user as *mut RunState<B, S, T, R, E, F, A>) };
            if run.panic.is_some() {
                return;
            }
            if let Err(payload) = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                let mut frame = unsafe { Frame::from_raw(ui) };
                let input = unsafe { Input::from_raw_ref(in_) };
                (run.build)(&mut frame, input);
            })) {
                run.panic = Some(payload);
                unsafe { sys::optics_app_quit() };
            }
        }

        extern "C" fn record_trampoline<B, S, T, R, E, F, A>(
            enc: *mut sys::optics_gfx_encoder,
            scale: f32,
            user: *mut std::os::raw::c_void,
        ) where
            B: FnMut(&mut Frame<'_>, &Input),
            S: FnMut(StartHost<'_>) -> bool,
            T: FnMut(StopHost<'_>),
            R: FnMut(RecordHost<'_>),
            E: FnMut(&mut window::sys::optics_window_event) -> bool,
            F: FnMut(FeedbackEvent),
            A: FnMut(&str, AnnouncementPriority),
        {
            let run = unsafe { &mut *(user as *mut RunState<B, S, T, R, E, F, A>) };
            if run.panic.is_some() {
                return;
            }
            if let Err(payload) = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                if let Some(r) = run.record.as_mut() {
                    r(unsafe { RecordHost::from_raw(enc, scale) });
                }
            })) {
                run.panic = Some(payload);
                unsafe { sys::optics_app_quit() };
            }
        }

        extern "C" fn start_trampoline<B, S, T, R, E, F, A>(
            ui: *mut sys::optics_ui,
            device: *mut sys::optics_gfx_device,
            user: *mut std::os::raw::c_void,
        ) -> bool
        where
            B: FnMut(&mut Frame<'_>, &Input),
            S: FnMut(StartHost<'_>) -> bool,
            T: FnMut(StopHost<'_>),
            R: FnMut(RecordHost<'_>),
            E: FnMut(&mut window::sys::optics_window_event) -> bool,
            F: FnMut(FeedbackEvent),
            A: FnMut(&str, AnnouncementPriority),
        {
            let run = unsafe { &mut *(user as *mut RunState<B, S, T, R, E, F, A>) };
            match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                match run.start.as_mut() {
                    Some(s) => s(unsafe { StartHost::from_raw(ui, device) }),
                    None => true,
                }
            })) {
                Ok(ok) => ok,
                Err(payload) => {
                    run.panic = Some(payload);
                    false
                }
            }
        }

        extern "C" fn stop_trampoline<B, S, T, R, E, F, A>(
            ui: *mut sys::optics_ui,
            device: *mut sys::optics_gfx_device,
            user: *mut std::os::raw::c_void,
        ) where
            B: FnMut(&mut Frame<'_>, &Input),
            S: FnMut(StartHost<'_>) -> bool,
            T: FnMut(StopHost<'_>),
            R: FnMut(RecordHost<'_>),
            E: FnMut(&mut window::sys::optics_window_event) -> bool,
            F: FnMut(FeedbackEvent),
            A: FnMut(&str, AnnouncementPriority),
        {
            let run = unsafe { &mut *(user as *mut RunState<B, S, T, R, E, F, A>) };
            if let Err(payload) = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                if let Some(t) = run.stop.as_mut() {
                    t(unsafe { StartHost::from_raw(ui, device) });
                }
            })) {
                if run.panic.is_none() {
                    run.panic = Some(payload);
                }
            }
        }

        extern "C" fn feedback_trampoline<B, S, T, R, E, F, A>(
            ev: *const sys::optics_ui_feedback_event,
            user: *mut std::os::raw::c_void,
        ) where
            B: FnMut(&mut Frame<'_>, &Input),
            S: FnMut(StartHost<'_>) -> bool,
            T: FnMut(StopHost<'_>),
            R: FnMut(RecordHost<'_>),
            E: FnMut(&mut window::sys::optics_window_event) -> bool,
            F: FnMut(FeedbackEvent),
            A: FnMut(&str, AnnouncementPriority),
        {
            if ev.is_null() || user.is_null() {
                return;
            }
            let run = unsafe { &mut *(user as *mut RunState<B, S, T, R, E, F, A>) };
            if run.panic.is_some() {
                return;
            }
            if let Err(payload) = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                if let Some(f) = run.feedback.as_mut() {
                    f(FeedbackEvent::from_raw(unsafe { *ev }));
                }
            })) {
                if run.panic.is_none() {
                    run.panic = Some(payload);
                }
                unsafe { sys::optics_app_quit() };
            }
        }

        extern "C" fn announce_trampoline<B, S, T, R, E, F, A>(
            text: *const std::os::raw::c_char,
            priority: sys::optics_ui_announcement_priority,
            user: *mut std::os::raw::c_void,
        ) where
            B: FnMut(&mut Frame<'_>, &Input),
            S: FnMut(StartHost<'_>) -> bool,
            T: FnMut(StopHost<'_>),
            R: FnMut(RecordHost<'_>),
            E: FnMut(&mut window::sys::optics_window_event) -> bool,
            F: FnMut(FeedbackEvent),
            A: FnMut(&str, AnnouncementPriority),
        {
            if text.is_null() || user.is_null() {
                return;
            }
            let run = unsafe { &mut *(user as *mut RunState<B, S, T, R, E, F, A>) };
            if run.panic.is_some() {
                return;
            }
            if let Err(payload) = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                if let Some(a) = run.announce.as_mut() {
                    let s = unsafe { std::ffi::CStr::from_ptr(text) }.to_string_lossy();
                    a(&s, AnnouncementPriority::from_raw(priority));
                }
            })) {
                if run.panic.is_none() {
                    run.panic = Some(payload);
                }
                unsafe { sys::optics_app_quit() };
            }
        }

        let user_ptr = &mut run_state as *mut _ as *mut std::os::raw::c_void;
        let record_fn: sys::optics_window_record_fn = if run_state.record.is_some() {
            Some(record_trampoline::<B, S, T, R, E, F, A>)
        } else {
            None
        };
        let start_fn: sys::optics_app_start_fn = if run_state.start.is_some() {
            Some(start_trampoline::<B, S, T, R, E, F, A>)
        } else {
            None
        };
        let stop_fn: sys::optics_app_stop_fn = if run_state.stop.is_some() {
            Some(stop_trampoline::<B, S, T, R, E, F, A>)
        } else {
            None
        };
        let event_fn: window::sys::optics_window_event_fn = if run_state.event.is_some() {
            Some(event_trampoline::<B, S, T, R, E, F, A>)
        } else {
            None
        };
        let feedback_fn: sys::optics_app_feedback_fn = if run_state.feedback.is_some() {
            Some(feedback_trampoline::<B, S, T, R, E, F, A>)
        } else {
            None
        };
        let announce_fn: sys::optics_app_announce_fn = if run_state.announce.is_some() {
            Some(announce_trampoline::<B, S, T, R, E, F, A>)
        } else {
            None
        };

        let cfg = sys::optics_app_opts {
            title: config.title.as_ptr(),
            app_id: config.app_id.as_ptr(),
            width: config.width,
            height: config.height,
            dark: config.dark,
            log_raw: config.log_raw,
            no_clear: config.no_clear,
            client_side_decorations: config.client_side_decorations,
            on_event: event_fn,
            start: start_fn,
            stop: stop_fn,
            build: Some(build_trampoline::<B, S, T, R, E, F, A>),
            record: record_fn,
            prepare: None,
            user: user_ptr,
            devtools: match config.devtools {
                DevtoolsMode::Off => sys::optics_app_devtools_mode::OPTICS_APP_DEVTOOLS_OFF,
                DevtoolsMode::Env => sys::optics_app_devtools_mode::OPTICS_APP_DEVTOOLS_ENV,
                DevtoolsMode::On => sys::optics_app_devtools_mode::OPTICS_APP_DEVTOOLS_ON,
            },
            announce: announce_fn,
            key_convention: key_convention_raw(config.key_convention),
            feedback: feedback_fn,
        };

        let rc = unsafe { sys::optics_app_run(&cfg) };
        if let Some(payload) = run_state.panic.take() {
            std::panic::resume_unwind(payload);
        }
        if rc != 0 {
            return Err(RunError::Platform(rc));
        }
        Ok(())
    }

    /// Request the active application window to close cleanly.
    pub fn quit() {
        unsafe { sys::optics_app_quit() };
    }

    /// Request one more frame at the display's active animation cadence.
    ///
    /// Thread-affine to the thread running [`Application::run`] (no-op outside
    /// an active app). From any foreign thread (worker or OS callback), wake
    /// the loop via `Application::post(Application::request_frame)`.
    pub fn request_frame() {
        unsafe { sys::optics_app_request_frame() };
    }

    /// Thread-safe: post a closure to run on the application main thread.
    /// Returns `true` if queued, `false` if no application loop is active.
    pub fn post<F: FnOnce() + Send + 'static>(f: F) -> bool {
        extern "C" fn trampoline<F: FnOnce() + Send + 'static>(user: *mut std::os::raw::c_void) {
            if user.is_null() {
                return;
            }
            // SAFETY: pointer was created by `Box::into_raw` below and is delivered once.
            let closure = unsafe { Box::from_raw(user as *mut F) };
            let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(closure));
        }
        let raw = Box::into_raw(Box::new(f)) as *mut std::os::raw::c_void;
        let rc = unsafe { sys::optics_app_post(Some(trampoline::<F>), raw) };
        if rc == 0 {
            true
        } else {
            // SAFETY: C did not accept ownership; reclaim the boxed closure.
            unsafe { drop(Box::from_raw(raw as *mut F)) };
            false
        }
    }

    /// Query the active application window's logical size (`(width, height)`).
    /// Returns `None` outside an active run.
    #[must_use]
    pub fn geometry() -> Option<(i32, i32)> {
        let mut w: i32 = 0;
        let mut h: i32 = 0;
        if unsafe { sys::optics_app_get_geometry(&mut w, &mut h) } {
            Some((w, h))
        } else {
            None
        }
    }

    /// Toggle runtime DevTools on the active application (ADR-0195).
    /// No-op when DevTools are compiled out or disabled for the run.
    pub fn toggle_devtools() {
        unsafe { sys::optics_app_toggle_devtools() };
    }

    /// Whether the running application resolves to the dark scheme: forced
    /// dark, or the live desktop preference. A field read, safe to poll per
    /// frame from a host that paints its own palette.
    #[must_use]
    pub fn prefers_dark() -> bool {
        unsafe { sys::optics_app_prefers_dark() }
    }
}

/// Holds the closures through the C trampolines. Generic over `B`, `S`, `T`,
/// `R` and `E` so each trampoline can cast the opaque `user` pointer back to
/// a type that knows the concrete closure shapes. When a slot is `None` the
/// matching trampoline is never installed.
struct RunState<B, S, T, R, E, F, A>
where
    B: FnMut(&mut Frame<'_>, &Input),
    S: FnMut(StartHost<'_>) -> bool,
    T: FnMut(StopHost<'_>),
    R: FnMut(RecordHost<'_>),
    E: FnMut(&mut window::sys::optics_window_event) -> bool,
    F: FnMut(FeedbackEvent),
    A: FnMut(&str, AnnouncementPriority),
{
    build: Box<B>,
    start: Option<Box<S>>,
    stop: Option<Box<T>>,
    record: Option<Box<R>>,
    event: Option<Box<E>>,
    feedback: Option<Box<F>>,
    announce: Option<Box<A>>,
    panic: Option<Box<dyn std::any::Any + Send>>,
}

/// The semantic cursor ui reports for the hovered widget, as the platform
/// cursor window shows for it. The application shell translates hints every
/// frame. Hosts that draw their own cursor can use the same mapping.
pub fn cursor_for_hint(hint: CursorHint) -> window::Cursor {
    match hint {
        CursorHint::Default => window::Cursor::Default,
        CursorHint::Pointer => window::Cursor::Pointer,
        CursorHint::Text => window::Cursor::Text,
        CursorHint::ResizeEw => window::Cursor::ResizeEw,
        CursorHint::ResizeNs => window::Cursor::ResizeNs,
        CursorHint::Grab => window::Cursor::Grab,
        CursorHint::Grabbing => window::Cursor::Grabbing,
        CursorHint::Busy => window::Cursor::Busy,
        CursorHint::Crosshair => window::Cursor::Crosshair,
        CursorHint::NotAllowed => window::Cursor::NotAllowed,
        CursorHint::ResizeNwse => window::Cursor::ResizeNwse,
        CursorHint::ResizeNesw => window::Cursor::ResizeNesw,
        CursorHint::Move => window::Cursor::Move,
        CursorHint::Copy => window::Cursor::Copy,
        CursorHint::ZoomIn => window::Cursor::ZoomIn,
        CursorHint::ZoomOut => window::Cursor::ZoomOut,
        CursorHint::Hidden => window::Cursor::Hidden,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn optics_ui_cursor_hints_map_to_platform_cursor_shapes() {
        assert_eq!(
            cursor_for_hint(CursorHint::Default),
            window::Cursor::Default
        );
        assert_eq!(
            cursor_for_hint(CursorHint::Pointer),
            window::Cursor::Pointer
        );
        assert_eq!(cursor_for_hint(CursorHint::Text), window::Cursor::Text);
        assert_eq!(
            cursor_for_hint(CursorHint::ResizeEw),
            window::Cursor::ResizeEw
        );
        assert_eq!(
            cursor_for_hint(CursorHint::ResizeNs),
            window::Cursor::ResizeNs
        );
        assert_eq!(cursor_for_hint(CursorHint::Grab), window::Cursor::Grab);
        assert_eq!(
            cursor_for_hint(CursorHint::Grabbing),
            window::Cursor::Grabbing
        );
    }

    #[test]
    fn config_new_rejects_interior_nul() {
        assert!(matches!(Config::new("a\0b"), Err(RunError::BadTitle)));
        assert!(matches!(Config::new("\0"), Err(RunError::BadTitle)));
    }

    #[test]
    fn config_new_defaults() {
        let cfg = Config::new("Demo").unwrap();
        assert_eq!(cfg.title.to_str().unwrap(), "Demo");
        assert_eq!(cfg.app_id.to_str().unwrap(), "org.optics.app");
        assert_eq!((cfg.width, cfg.height), (960, 640));
        assert!(!cfg.dark);
        assert!(!cfg.log_raw);
        assert!(!cfg.no_clear);
        assert!(!cfg.client_side_decorations);
        assert_eq!(cfg.devtools, DevtoolsMode::Off);
    }

    #[test]
    fn config_builders_set_fields() {
        let cfg = Config::new("x")
            .unwrap()
            .app_id("io.example.Demo")
            .unwrap()
            .size(720, 480)
            .client_side_decorations()
            .force_dark()
            .log_raw()
            .no_clear()
            .devtools(DevtoolsMode::Env);
        assert_eq!((cfg.width, cfg.height), (720, 480));
        assert_eq!(cfg.app_id.to_str().unwrap(), "io.example.Demo");
        assert!(cfg.dark);
        assert!(cfg.log_raw);
        assert!(cfg.no_clear);
        assert!(cfg.client_side_decorations);
        assert_eq!(cfg.devtools, DevtoolsMode::Env);
    }

    #[test]
    fn version_matches_cargo_package_and_window() {
        assert_eq!(version(), env!("CARGO_PKG_VERSION"));
        assert_eq!(version_number(), window::version_number());
        let mut parts = version().split('.');
        let major: u32 = parts.next().unwrap().parse().unwrap();
        let minor: u32 = parts.next().unwrap().parse().unwrap();
        let patch: u32 = parts.next().unwrap().parse().unwrap();
        assert!(version_check(major, minor, patch));
        assert!(!version_check(major + 1, 0, 0));
    }

    #[test]
    fn run_error_display() {
        assert_eq!(
            RunError::Platform(7).to_string(),
            "optics_app_run exited with code 7"
        );
        assert_eq!(
            RunError::BadTitle.to_string(),
            "window title contains an interior NUL byte"
        );
        assert_eq!(
            RunError::BadAppId.to_string(),
            "application ID contains an interior NUL byte"
        );
    }

    #[test]
    fn config_rejects_interior_nul_in_app_id() {
        assert!(matches!(
            Config::new("Demo").unwrap().app_id("io.example\0Demo"),
            Err(RunError::BadAppId)
        ));
    }

    #[test]
    fn reexported_motion_module_is_reachable() {
        let mut s = crate::ui::motion::Spring::new(0.0);
        let v = s.advance(
            1.0,
            crate::ui::motion::SpringParams::snappy(),
            1.0 / 60.0,
            true,
        );
        assert_eq!(v, 1.0);
    }

    #[test]
    fn runtime_controls_outside_active_loop_are_safe() {
        assert_eq!(Application::geometry(), None);
        assert!(!Application::post(|| {}));
        Application::request_frame();
    }

    /// Compile-only check that the full-lifecycle entry point keeps its
    /// signature (start/stop trampolines wired, ADR-0045). Never called:
    /// it would open a window.
    #[allow(dead_code)]
    fn run_with_lifecycle_signature() {
        let cfg = Config::new("sig").unwrap();
        let _ = Application::run_with_lifecycle(
            cfg,
            None::<fn(StartHost<'_>) -> bool>,
            None::<fn(StopHost<'_>)>,
            |_f: &mut Frame<'_>, _i: &Input| {},
            None::<fn(RecordHost<'_>)>,
        );
    }
}

#[cfg(test)]
mod key_convention_tests {
    use super::*;

    #[test]
    fn maps_every_convention_to_its_c_value() {
        use sys::optics_ui_key_convention as K;
        assert_eq!(key_convention_raw(None), K::OPTICS_UI_KEYS_NATIVE);
        assert_eq!(
            key_convention_raw(Some(ui::KeyConvention::Pc)),
            K::OPTICS_UI_KEYS_PC
        );
        assert_eq!(
            key_convention_raw(Some(ui::KeyConvention::Mac)),
            K::OPTICS_UI_KEYS_MAC
        );
    }
}
