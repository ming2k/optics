use crate::sys;

/// A build-level capability. See the C header (`window/capability.h`) for
/// each value's degradation contract.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Capability {
    WindowControl,
    ThemeWatch,
    A11y,
    FileDialog,
    Clipboard,
    PrimarySelection,
    Tablet,
    DropTarget,
    Decorations,
    FractionalScale,
    DragSource,
    ActivationToken,
}

impl Capability {
    fn raw(self) -> sys::optics_window_capability {
        use sys::optics_window_capability as C;
        match self {
            Self::WindowControl => C::OPTICS_WINDOW_CAP_WINDOW_CONTROL,
            Self::ThemeWatch => C::OPTICS_WINDOW_CAP_THEME_WATCH,
            Self::A11y => C::OPTICS_WINDOW_CAP_A11Y,
            Self::FileDialog => C::OPTICS_WINDOW_CAP_FILE_DIALOG,
            Self::Clipboard => C::OPTICS_WINDOW_CAP_CLIPBOARD,
            Self::PrimarySelection => C::OPTICS_WINDOW_CAP_PRIMARY_SELECTION,
            Self::Tablet => C::OPTICS_WINDOW_CAP_TABLET,
            Self::DropTarget => C::OPTICS_WINDOW_CAP_DROP_TARGET,
            Self::Decorations => C::OPTICS_WINDOW_CAP_DECORATIONS,
            Self::FractionalScale => C::OPTICS_WINDOW_CAP_FRACTIONAL_SCALE,
            Self::DragSource => C::OPTICS_WINDOW_CAP_DRAG_SOURCE,
            Self::ActivationToken => C::OPTICS_WINDOW_CAP_ACTIVATION_TOKEN,
        }
    }
}

/// Does this build implement `capability`? Static per-build answer,
/// callable before `optics_app::Application::run`, from any thread. Branch your UI
/// on this — not on platform names.
pub fn supports(capability: Capability) -> bool {
    unsafe { sys::optics_window_supports(capability.raw()) }
}

/// The backend this liboptics_window was built with: `"wayland"`, `"win32"`,
/// `"cocoa"`, `"android"`, or `"none"`. For diagnostics; prefer [`supports`]
/// for behaviour.
pub fn backend_name() -> &'static str {
    unsafe {
        std::ffi::CStr::from_ptr(sys::optics_window_backend_name())
            .to_str()
            .unwrap_or("unknown")
    }
}
