use crate::sys;

/// A ui operation failed.
///
/// Carries the *gfx diagnostic*, not just the result code. The code alone
/// (`OPTICS_GFX_ERROR_INVALID_ARGUMENT`) cannot distinguish a degenerate rect from an
/// out-of-bounds one from a double-begun pass, and every one of those needs a
/// different fix. gfx records which entry point failed, at which source line,
/// with a human-readable message, and discards it unless the caller reads it at
/// the failure site — so the read has to happen here, in the constructor, and
/// the detail has to travel with the error.
///
/// This is why the type is not `#[error("... {0:?}")]` over a bare
/// `optics_gfx_result`: that shape throws the diagnostic away at exactly the moment it
/// is the only thing that can explain the failure.
#[derive(Debug)]
pub enum Error {
    /// `optics_ui_create` returned a non-OK `optics_gfx_result`.
    Create(GfxDiagnostic),
    /// Snapshot publication or execution returned a non-OK `optics_gfx_result`.
    Render(GfxDiagnostic),
}

/// The gfx diagnostic behind a failed ui call.
///
/// `optics_ui_sys` binds the enum from its own build of the C headers, so its
/// `optics_gfx_result` is a nominally distinct type from `optics_gfx::sys`'s even though both
/// mirror the same C enum. Bridging on the discriminant would need a
/// `TryFrom<i32>` that bindgen does not emit, and would be a conversion whose
/// only purpose is to satisfy the type checker. Carrying the code plus gfx's
/// own rendered diagnostic instead keeps the information and skips the dance: the
/// message is what a human needs, and it comes from the same thread-local slot
/// either way.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GfxDiagnostic {
    /// The `optics_gfx_result` discriminant, as gfx reported it.
    pub code: i32,
    /// `"{OPTICS_GFX_ERROR_...}"` — the enum's own name, so logs stay greppable.
    pub code_name: String,
    /// gfx entry point that failed, e.g. `"optics_gfx_canvas_begin"`.
    pub function: Option<String>,
    /// Source file inside gfx, and the line in it.
    pub file: Option<String>,
    pub line: i32,
    /// Human-readable detail: which argument, which bound, which state.
    pub message: Option<String>,
    /// Backend result (e.g. `VkResult` as i32) when relevant.
    pub backend_code: i32,
}

impl GfxDiagnostic {
    /// Build a diagnostic from a raw result, for tests and for any binding that
    /// needs to render a failure it captured itself.
    ///
    /// Public because the *contract* — losing the detail is a silent regression —
    /// can only be pinned by a test, and a test has no access to the private
    /// `Error` constructors.
    #[doc(hidden)]
    pub fn for_test(rc: sys::optics_gfx_result) -> Self {
        Self::read(rc)
    }

    fn read(rc: sys::optics_gfx_result) -> Self {
        /* Read the thread-local slot *here*, at the failure site: gfx overwrites
         * it on the next failing call, so a later read would describe a different
         * error — or none. `last()` returns `None` when the slot is empty or
         * holds an unrelated code, which is the "no detail recorded" case. */
        match optics_gfx::ErrorInfo::last() {
            Some(info) => GfxDiagnostic {
                code: rc as i32,
                code_name: format!("{rc:?}"),
                function: info.function,
                file: info.file,
                line: info.line,
                message: info.message,
                backend_code: info.backend_code,
            },
            None => GfxDiagnostic {
                code: rc as i32,
                code_name: format!("{rc:?}"),
                function: None,
                file: None,
                line: 0,
                message: None,
                backend_code: 0,
            },
        }
    }
}

impl std::fmt::Display for GfxDiagnostic {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{}", self.code_name)?;
        if let Some(function) = &self.function {
            write!(f, " at {function}")?;
            if let Some(file) = &self.file {
                write!(f, " ({file}:{})", self.line)?;
            }
        }
        if let Some(message) = &self.message {
            write!(f, ": {message}")?;
        }
        Ok(())
    }
}

impl Error {
    /// Build from a gfx result, reading the thread-local diagnostic while it
    /// still describes *this* call.
    ///
    /// `optics_gfx::ErrorInfo::last_if` declines a stale diagnostic whose code belongs
    /// to a different call, so a missing detail means "gfx did not record one
    /// for this code" rather than "the detail was lost on the way here".
    pub(crate) fn from_result(ctor: fn(GfxDiagnostic) -> Self, rc: sys::optics_gfx_result) -> Self {
        ctor(GfxDiagnostic::read(rc))
    }
}

impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Error::Create(info) => write!(f, "optics_ui_create failed: {info}"),
            Error::Render(info) => write!(f, "snapshot operation failed: {info}"),
        }
    }
}

impl std::error::Error for Error {}
