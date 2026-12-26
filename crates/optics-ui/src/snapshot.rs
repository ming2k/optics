use crate::{A11yNode, A11yRole, Error, Rect, Ui, sys};
use std::ptr;

/// Owned immutable visual publication. It may outlive its source UI.
pub struct Snapshot {
    raw: *mut sys::optics_ui_scene_snapshot,
}

impl Snapshot {
    pub fn generation(&self) -> u64 {
        // SAFETY: self owns a live snapshot.
        unsafe { sys::optics_ui_snapshot_generation(self.raw) }
    }

    /// Take a second owner of this snapshot.
    ///
    /// `optics_ui_snapshot_retain` refcounts, but the Rust handle models a single
    /// owner, so a caller that needs to keep one scene *and* hand it to
    /// `activate`/`submit` — a host caching a last-good scene, for instance —
    /// had no way to express it. Without this the only options were to copy the
    /// display list or to give up the reference, and giving it up is exactly
    /// what a fallback scene must not do.
    ///
    /// Both handles must be dropped independently; each releases one reference.
    #[must_use]
    pub fn retain(&self) -> Snapshot {
        // SAFETY: self owns a live snapshot; retain is atomic and returns the
        // same pointer, which the new owner releases in its own Drop.
        let raw = unsafe { sys::optics_ui_snapshot_retain(self.raw) };
        Snapshot { raw }
    }

    /// Execute this snapshot inside an open Canvas session.
    ///
    /// # Safety
    /// `canvas` must be live, exclusively writable, and inside an open session
    /// on the device that owns any GPU resources captured by this snapshot.
    pub unsafe fn submit(&self, canvas: *mut sys::optics_gfx_canvas) -> Result<(), Error> {
        // SAFETY: caller guarantees the canvas state; self retains the snapshot.
        let rc = unsafe { sys::optics_ui_snapshot_submit(self.raw, canvas) };
        if rc != sys::optics_gfx_result::OPTICS_GFX_OK {
            return Err(Error::from_result(Error::Render, rc));
        }
        Ok(())
    }

    /// Walk this immutable snapshot's semantic accessibility tree in pre-order.
    #[must_use]
    pub fn accessibility_nodes(&self) -> Vec<A11yNode> {
        unsafe extern "C" fn visit(
            s: *const sys::optics_ui_semantics,
            bounds: sys::optics_gfx_rect,
            id: sys::optics_ui_id,
            parent: sys::optics_ui_id,
            user: *mut std::os::raw::c_void,
        ) {
            if s.is_null() || user.is_null() {
                return;
            }
            let out = unsafe { &mut *(user as *mut Vec<A11yNode>) };
            let sem = unsafe { &*s };
            let opt_str = |ptr: *const std::os::raw::c_char| -> Option<String> {
                if ptr.is_null() {
                    None
                } else {
                    Some(
                        unsafe { std::ffi::CStr::from_ptr(ptr) }
                            .to_string_lossy()
                            .into_owned(),
                    )
                }
            };
            out.push(A11yNode {
                id,
                parent,
                role: A11yRole::from_raw(sem.role),
                name: opt_str(sem.name),
                value: opt_str(sem.value),
                description: opt_str(sem.description),
                flags: sem.flags,
                bounds: Rect {
                    x: bounds.x,
                    y: bounds.y,
                    w: bounds.w,
                    h: bounds.h,
                },
            });
        }

        let mut nodes = Vec::new();
        // SAFETY: `self.raw` is a live snapshot and `nodes` outlives the synchronous walk.
        unsafe {
            sys::optics_ui_snapshot_accessibility_walk(
                self.raw,
                Some(visit),
                (&mut nodes as *mut Vec<A11yNode>).cast(),
            );
        }
        nodes
    }
}

impl Drop for Snapshot {
    fn drop(&mut self) {
        // SAFETY: release exactly this owner's reference.
        unsafe { sys::optics_ui_snapshot_release(self.raw) };
    }
}

// SAFETY: Snapshot is an owned, immutable visual publication; internal refcounts
// are atomic and reading its geometry/generation is thread-safe.
unsafe impl Send for Snapshot {}
unsafe impl Sync for Snapshot {}

impl Ui {
    /// Publish owned visuals for the last built frame.
    pub fn snapshot(&mut self) -> Result<Snapshot, Error> {
        let mut raw = ptr::null_mut();
        // SAFETY: the UI is uniquely borrowed and the output slot is valid.
        let rc = unsafe { sys::optics_ui_snapshot_create(self.as_raw(), &mut raw) };
        if rc != sys::optics_gfx_result::OPTICS_GFX_OK {
            return Err(Error::from_result(Error::Render, rc));
        }
        Ok(Snapshot { raw })
    }

    /// Activate the snapshot that the host successfully presented.
    pub fn activate(&mut self, snapshot: &Snapshot) -> Result<(), Error> {
        // SAFETY: both objects are live; C validates their identity and generation.
        let rc = unsafe { sys::optics_ui_snapshot_activate(self.as_raw(), snapshot.raw) };
        if rc != sys::optics_gfx_result::OPTICS_GFX_OK {
            return Err(Error::from_result(Error::Render, rc));
        }
        Ok(())
    }
}
