use crate::sys;

/// Monotonic clock in nanoseconds (`optics_window_now_ns`).
///
/// Uses the same clock as window's pacing deadlines and wake timers
/// (`CLOCK_MONOTONIC` on POSIX, `QueryPerformanceCounter` on Windows). Only
/// differences are meaningful; the epoch is unspecified. Safe to call from any
/// thread, with or without an active application loop.
#[must_use]
pub fn now_ns() -> i64 {
    // SAFETY: pure thread-safe monotonic clock read.
    unsafe { sys::optics_window_now_ns() }
}

/// Request one more frame at window's active animation cadence.
///
/// Call this during a build or record callback while host-owned, time-based
/// content is moving. Repeating it every frame sustains the animation; once
/// requests stop, window can return to its low-power idle cadence. Calls outside
/// an active `optics_app::Application::run` are harmless no-ops.
pub fn request_animation_frame() {
    unsafe { sys::optics_window_request_animation_frame() };
}

/// Schedule a one-shot wake of the event loop after at most `delay_ms`
/// milliseconds (Optics ADR-0178). Ideal for demand-driven caret blink flips
/// and idle autosave deadlines while keeping idle CPU at 0%.
pub fn schedule_wake_ms(delay_ms: u32) {
    unsafe { sys::optics_window_schedule_wake_ms(delay_ms) };
}

/// Declare the current frame's host canvas content static.
///
/// Recorded host content is opaque to ui, so the backend normally
/// keeps painting every scheduled frame — including a full clear to the
/// theme background. When the host knows its scene is pixel-identical to
/// what is already on screen (a paused animation, a settled audio
/// visualizer), this call lets the backend skip the entire
/// record → clear → submit → present cycle: no swapchain image is
/// committed and the GPU does no host work, unloading the compositor
/// exactly like a host without a record callback.
///
/// The declaration covers one frame only and must be re-issued every frame
/// it applies to — call it from the **build** callback (build runs on every
/// scheduled frame, including skipped ones; a declaration made in record is
/// cleared with the first skipped frame and the cadence bounces back).
/// Any user input, a resize or buffer-scale change, a following
/// [`request_animation_frame`], or ui-reported chrome damage forces the
/// next frame to present again.
///
/// While static, the backend keeps a low idle tick (~4 Hz) so build (and
/// record, when it chooses) still run and the host can resume animating on
/// its own. No-op without an active app or without a record callback.
pub fn record_mark_static() {
    unsafe { sys::optics_window_record_mark_static() };
}

/// Skips this frame's render/present while keeping the active-rate cadence.
///
/// The host promises the canvas content is unchanged from the last
/// *presented* frame but is still streaming — the media-cadence pattern:
/// a 30 fps visualizer on a 60 Hz display renders on its stage ticks and
/// declares skip on the in-between frames while calling
/// [`request_animation_frame`] as usual. Only the begin → clear → record →
/// present work for this frame is suppressed; the next deadline stays armed
/// at the active rate (no decay to the ~4 Hz idle tick).
///
/// Mutually exclusive per frame with [`record_mark_static`] (skip wins for
/// rendering only when the static path would also have skipped; prefer
/// declaring exactly one). Unlike [`record_mark_static`], a fresh
/// [`request_animation_frame`] does **not** veto this declaration — the two
/// together are precisely the streaming shape. Any user input, a resize or
/// buffer-scale change, or ui-reported chrome damage still forces a real
/// present. Call from the **build** callback; consumed once, re-issue every
/// frame it applies to. No-op without an active app or without a record
/// callback.
pub fn request_frame_skip_render() {
    unsafe { sys::optics_window_request_frame_skip_render() };
}

// =====================================================================
//  Cross-thread wakeup (window/loop.h — the ONLY thread-safe window entry point)
// =====================================================================

/// Schedule `f` to run on the window main thread, outside any
/// `optics_ui_begin/end` pair.
///
/// This is the one window API that is safe to call from ANY thread; it is
/// how a worker thread wakes the loop (the loop may be idle at ~4 Hz —
/// post to get a frame promptly). FIFO per posting thread. Returns
/// `false` when no run loop is active (the closure is dropped immediately
/// without running).
///
/// The closure runs on the main thread on a best-effort basis; panics
/// inside `f` are caught at the FFI boundary so they cannot unwind across C.
pub fn post_to_main_thread<F: FnOnce() + Send + 'static>(f: F) -> bool {
    // Box<dyn FnOnce + Send> is callable through a stable vtable-less
    // trampoline: we leak the box into a raw pointer and reclaim it in
    // the extern callback (the standard pattern for C callbacks with a
    // void* userdata).
    extern "C" fn trampoline(user: *mut std::ffi::c_void) {
        if user.is_null() {
            return;
        }
        let boxed = unsafe { Box::from_raw(user as *mut Box<dyn FnOnce() + Send>) };
        let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            boxed();
        }));
    }
    let boxed: Box<Box<dyn FnOnce() + Send>> = Box::new(Box::new(f));
    let raw = Box::into_raw(boxed) as *mut std::ffi::c_void;
    let rc = unsafe { sys::optics_window_post_to_main_thread(Some(trampoline), raw) };
    if rc != 0 {
        // SAFETY: `optics_window_post_to_main_thread` rejected the job, so
        // `trampoline` will never run; reclaim the box to avoid leaking it.
        drop(unsafe { Box::from_raw(raw as *mut Box<dyn FnOnce() + Send>) });
        return false;
    }
    true
}
