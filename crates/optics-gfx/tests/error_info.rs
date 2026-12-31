//! ErrorInfo / Error::last_info — thread-local diagnostics surfaced safely.
//!
//! Contract (C <optics/gfx/core.h>): the most recent failure on THIS thread is
//! recorded with function/file/line/message; strings are owned by gfx and
//! valid until the next gfx error. The safe mirror copies them.

use optics_gfx::Error;

/// Force a deterministic failure: a zero-sized CPU canvas is invalid.
fn failing_call() -> Result<(), Error> {
    let c = optics_gfx::Canvas::new_cpu(0, 0, 1.0)?;
    let _ = c;
    unreachable!("0x0 canvas must not create")
}

#[test]
fn last_error_carries_structured_context() {
    let err = failing_call().expect_err("creation must fail");
    // Display must include the result string AND, when the thread slot
    // matches, the recorded context (function/file/message).
    let msg = err.to_string();
    assert!(msg.contains("gfx error"), "got: {msg}");

    let info = err.last_info().expect("thread-local diagnostic recorded");
    assert_eq!(info.code, err.0, "diagnostic must match the failing code");
    assert!(
        info.function
            .as_deref()
            .is_some_and(|f| f.contains("canvas")),
        "function should name the failing entry point, got {:?}",
        info.function
    );
    assert!(info.file.is_some(), "file should be recorded");
}

#[test]
fn stale_diagnostic_is_not_attached_to_unrelated_code() {
    let first = failing_call().unwrap_err();
    assert!(first.last_info().is_some());
    let unrelated =
        Error::from_raw(optics_gfx::sys::optics_gfx_result::OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    assert_ne!(unrelated.0, first.0);
    assert!(unrelated.last_info().is_none());
}

#[test]
fn version_wrappers_agree_with_linked_library() {
    assert_eq!(optics_gfx::version(), env!("CARGO_PKG_VERSION"));
    let major: u32 = env!("CARGO_PKG_VERSION_MAJOR").parse().unwrap();
    let minor: u32 = env!("CARGO_PKG_VERSION_MINOR").parse().unwrap();
    let patch: u32 = env!("CARGO_PKG_VERSION_PATCH").parse().unwrap();
    assert_eq!(
        optics_gfx::version_number(),
        major << 16 | minor << 8 | patch
    );
    assert_eq!(optics_gfx::HEADER_VERSION, (major, minor, patch));
    assert!(optics_gfx::version_matches_headers());
    assert!(optics_gfx::version_check(major, minor, patch));
    assert!(!optics_gfx::version_check(major, minor, patch + 1));
    if minor > 0 {
        assert!(!optics_gfx::version_check(major, minor - 1, 255));
    }
}
