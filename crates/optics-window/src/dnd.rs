use crate::{Capability, supports, sys};

/// Action bitflags for Drag-and-Drop.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DndAction(pub u32);

impl DndAction {
    pub const NONE: Self =
        Self(sys::optics_window_dnd_action::OPTICS_WINDOW_DND_ACTION_NONE as u32);
    pub const COPY: Self =
        Self(sys::optics_window_dnd_action::OPTICS_WINDOW_DND_ACTION_COPY as u32);
    pub const MOVE: Self =
        Self(sys::optics_window_dnd_action::OPTICS_WINDOW_DND_ACTION_MOVE as u32);
    pub const LINK: Self =
        Self(sys::optics_window_dnd_action::OPTICS_WINDOW_DND_ACTION_LINK as u32);
    pub const ASK: Self = Self(sys::optics_window_dnd_action::OPTICS_WINDOW_DND_ACTION_ASK as u32);
}

/// Why a drag session could not be started.
///
/// `optics_window_dnd_start` collapses every failure to `-1`; the distinction that
/// matters to a caller is whether the platform can drag at all
/// ([`DndError::Unsupported`], the answer on a backend without a drag
/// implementation) or whether an otherwise capable backend refused this
/// particular session (no active window, a drag already in flight).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DndError {
    /// No drag-and-drop implementation on this platform or build.
    Unsupported,
    /// The platform implements drag-and-drop but refused this session.
    Rejected,
}

impl std::fmt::Display for DndError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            DndError::Unsupported => {
                write!(f, "drag-and-drop is not supported on this platform")
            }
            DndError::Rejected => write!(f, "the platform refused to start the drag session"),
        }
    }
}

impl std::error::Error for DndError {}

/// Start an outgoing drag session.
///
/// The payload is copied by the backend before this returns, so `text` is
/// only borrowed for the duration of the call.
pub fn start_drag(text: &str, actions: DndAction) -> Result<(), DndError> {
    let src = sys::optics_window_dnd_source {
        actions: actions.0,
        mime_types: std::ptr::null(),
        mime_count: 0,
        static_text: text.as_ptr() as *const std::ffi::c_char,
        static_text_len: text.len(),
        callbacks: unsafe { std::mem::zeroed() },
    };
    let rc = unsafe { sys::optics_window_dnd_start(&src) };
    if rc == 0 {
        Ok(())
    } else if supports(Capability::DragSource) {
        Err(DndError::Rejected)
    } else {
        Err(DndError::Unsupported)
    }
}

/// Query whether a drag session is currently active.
pub fn is_active() -> bool {
    unsafe { sys::optics_window_dnd_is_active() }
}

/// Cancel any active drag session.
pub fn cancel() {
    unsafe { sys::optics_window_dnd_cancel() }
}
