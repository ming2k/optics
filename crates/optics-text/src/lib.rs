//! Safe Rust bindings for **text** — HarfBuzz text shaping, layout metrics, and dynamic glyph atlas runtime (ADR-0016, ADR-0170).

#![deny(rust_2018_idioms)]

use optics_gfx::{Arena, CanvasCommands, Device, Encoder};

pub use optics_gfx as gfx;
pub use optics_gfx::Error;
pub use optics_text_sys as sys;

/// Library version string returned by `liboptics_text`.
pub fn version() -> &'static str {
    // SAFETY: optics_text_version_string returns a static NUL-terminated string.
    unsafe { std::ffi::CStr::from_ptr(sys::optics_text_version_string()) }
        .to_str()
        .unwrap_or("?")
}

/// Packed `(major << 16) | (minor << 8) | patch` version integer.
pub fn version_number() -> u32 {
    // SAFETY: pure query.
    unsafe { sys::optics_text_version_number() }
}

/// Returns `true` when the linked `liboptics_text` is at least `major.minor.patch`.
pub fn version_check(major: u32, minor: u32, patch: u32) -> bool {
    // SAFETY: pure query; the C signature takes int32s.
    unsafe { sys::optics_text_version_check(major as i32, minor as i32, patch as i32) }
}

pub(crate) fn check(rc: optics_text_sys::optics_gfx_result) -> Result<(), Error> {
    Error::check_raw(rc)
}

/// How a run looks: size, weight, family, and (premultiplied) colour.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Style {
    pub size_px: f32,
    pub weight: f32,
    pub color: u32,
    pub family: optics_text_sys::optics_text_family,
    pub italic: bool,
}

pub use optics_text_sys::optics_text_family as Family;

impl Style {
    pub fn new(size_px: f32, color: u32) -> Self {
        Self {
            size_px,
            weight: 0.0,
            color,
            family: optics_text_sys::optics_text_family::OPTICS_TEXT_FAMILY_DEFAULT,
            italic: false,
        }
    }

    pub fn with_family(mut self, family: Family) -> Self {
        self.family = family;
        self
    }

    pub fn with_italic(mut self, italic: bool) -> Self {
        self.italic = italic;
        self
    }

    pub fn with_weight(mut self, weight: f32) -> Self {
        self.weight = weight;
        self
    }

    fn to_sys(self) -> optics_text_sys::optics_text_style {
        optics_text_sys::optics_text_style {
            size_px: self.size_px,
            weight: self.weight,
            color: self.color,
            family: self.family,
            italic: self.italic,
        }
    }
}

/// Shaped extent of a run, in logical pixels.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Metrics {
    pub width: f32,
    pub height: f32,
    pub baseline: f32,
}

impl From<optics_text_sys::optics_text_metrics> for Metrics {
    fn from(m: optics_text_sys::optics_text_metrics) -> Self {
        Self {
            width: m.width,
            height: m.height,
            baseline: m.baseline,
        }
    }
}

/// A horizontal span `[x0, x1)` in logical pixels.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct XRange {
    pub x0: f32,
    pub x1: f32,
}

/// The shaping / layout / atlas context. One per device; thread-affine.
pub struct Text {
    raw: *mut optics_text_sys::optics_text_ctx,
}

impl Text {
    pub fn new(device: &Device) -> Result<Text, Error> {
        Self::create(device.as_raw(), 1.0)
    }

    pub fn measure_only() -> Result<Text, Error> {
        Self::create(std::ptr::null_mut(), 1.0)
    }

    fn create(device: *mut optics_text_sys::optics_gfx_device, scale: f32) -> Result<Text, Error> {
        let desc = optics_text_sys::optics_text_desc { device, scale };
        let mut out: *mut optics_text_sys::optics_text_ctx = std::ptr::null_mut();
        check(unsafe { optics_text_sys::optics_text_create(&desc, &mut out) })?;
        debug_assert!(!out.is_null());
        Ok(Text { raw: out })
    }

    pub fn set_scale(&self, scale: f32) {
        unsafe { optics_text_sys::optics_text_set_scale(self.raw, scale) };
    }

    pub fn scale(&self) -> f32 {
        unsafe { optics_text_sys::optics_text_scale(self.raw) }
    }

    pub fn default_family(&self) -> Family {
        unsafe { optics_text_sys::optics_text_default_family(self.raw) }
    }

    pub fn set_default_family(&self, family: Family) {
        unsafe { optics_text_sys::optics_text_set_default_family(self.raw, family) };
    }

    /// Set the BCP-47 language tag used for HarfBuzz OpenType `locl` shaping
    /// (e.g. `"zh-Hans"`, `"ja"`, `"en"`). Passing `None` or `Some("")` resets
    /// to the process-default locale. No-op when the tag is unchanged.
    pub fn set_language(&self, bcp47: Option<&str>) {
        let c = bcp47.and_then(|s| std::ffi::CString::new(s).ok());
        let ptr = c.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        unsafe { optics_text_sys::optics_text_set_language(self.raw, ptr) };
    }

    /// The active explicit BCP-47 language tag, or `None` when using the
    /// process-default locale.
    pub fn language(&self) -> Option<String> {
        let ptr = unsafe { optics_text_sys::optics_text_language(self.raw) };
        if ptr.is_null() {
            return None;
        }
        unsafe { std::ffi::CStr::from_ptr(ptr) }
            .to_str()
            .ok()
            .map(str::to_owned)
    }

    pub fn compact(&self) {
        unsafe { optics_text_sys::optics_text_compact(self.raw) };
    }

    /// Shaping, glyph and layout cache counters.
    ///
    /// The load-bearing reading is `paragraph_misses`: a steady-state frame
    /// must not advance it. A miss means the frame re-shaped (and re-allocated)
    /// a string it also laid out on the previous frame, which is both the most
    /// expensive text path in the engine and a violation of the
    /// zero-allocation frame contract. Call this before and after a repeated
    /// frame and compare — that is how a host proves its text is cache-stable
    /// instead of assuming it.
    #[must_use]
    pub fn stats(&self) -> optics_text_sys::optics_text_stats {
        let mut out = optics_text_sys::optics_text_stats::default();
        // SAFETY: `raw` is a live context owned by `self`.
        unsafe { optics_text_sys::optics_text_get_stats(self.raw, &mut out) };
        out
    }

    pub fn measure(&self, text: &str, style: &Style) -> Metrics {
        let s = style.to_sys();
        let opts = optics_text_sys::optics_text_measure_opts {
            utf8: text.as_ptr().cast(),
            len: text.len(),
            style: &s,
        };
        unsafe { optics_text_sys::optics_text_measure(self.raw, &opts) }.into()
    }

    pub fn draw(
        &self,
        canvas: &CanvasCommands<'_>,
        arena: &Arena,
        x: f32,
        y: f32,
        text: &str,
        style: &Style,
    ) {
        let s = style.to_sys();
        let opts = optics_text_sys::optics_text_draw_opts {
            canvas: canvas.as_raw(),
            arena: arena.as_raw(),
            x,
            y,
            utf8: text.as_ptr().cast(),
            len: text.len(),
            style: &s,
            outline_color: 0,
            outline_width: 0.0,
        };
        unsafe { optics_text_sys::optics_text_draw(self.raw, &opts) };
    }

    /// Record shaped glyph runs for `text` at `(x, y)` (logical pixels) into an
    /// [`Encoder`] display list without requiring a live GPU canvas pass.
    pub fn record(
        &self,
        encoder: &mut Encoder,
        x: f32,
        y: f32,
        text: &str,
        style: &Style,
    ) -> Result<(), Error> {
        self.record_outlined(encoder, x, y, text, style, 0, 0.0)
    }

    /// Record shaped glyph runs with an optional contour outline (`outline_width > 0.0`).
    #[allow(clippy::too_many_arguments)]
    pub fn record_outlined(
        &self,
        encoder: &mut Encoder,
        x: f32,
        y: f32,
        text: &str,
        style: &Style,
        outline_color: u32,
        outline_width: f32,
    ) -> Result<(), Error> {
        let opts = optics_text_sys::optics_text_record_opts {
            encoder: encoder.as_raw(),
            x,
            y,
            utf8: text.as_ptr() as *const std::os::raw::c_char,
            len: text.len(),
            style: style.to_sys(),
            outline_color,
            outline_width,
        };
        // SAFETY: self.raw and encoder.as_raw() are live; text outlives the call.
        check(unsafe { optics_text_sys::optics_text_record(self.raw, &opts) })
    }

    pub fn x_for_byte(&self, text: &str, byte: usize, style: &Style) -> f32 {
        let s = style.to_sys();
        let opts = optics_text_sys::optics_text_x_for_byte_opts {
            utf8: text.as_ptr().cast(),
            len: text.len(),
            byte,
            style: &s,
        };
        unsafe { optics_text_sys::optics_text_x_for_byte(self.raw, &opts) }
    }

    pub fn byte_for_x(&self, text: &str, local_x: f32, style: &Style) -> usize {
        let s = style.to_sys();
        let opts = optics_text_sys::optics_text_byte_for_x_opts {
            utf8: text.as_ptr().cast(),
            len: text.len(),
            local_x,
            style: &s,
        };
        unsafe { optics_text_sys::optics_text_byte_for_x(self.raw, &opts) }
    }

    pub fn selection_rects(&self, text: &str, lo: usize, hi: usize, style: &Style) -> Vec<XRange> {
        let s = style.to_sys();
        let mut cap: usize = 16;
        let mut buf = vec![optics_text_sys::optics_text_xrange { x0: 0.0, x1: 0.0 }; cap];
        loop {
            let opts = optics_text_sys::optics_text_selection_rects_opts {
                utf8: text.as_ptr().cast(),
                len: text.len(),
                lo,
                hi,
                style: &s,
                out: buf.as_mut_ptr(),
                max: buf.len() as i32,
            };
            let n = unsafe { optics_text_sys::optics_text_selection_rects(self.raw, &opts) };
            let count = n.max(0) as usize;
            if count < cap || cap >= 1024 {
                return buf
                    .into_iter()
                    .take(count)
                    .map(|r| XRange { x0: r.x0, x1: r.x1 })
                    .collect();
            }
            cap *= 2;
            buf.resize(
                cap,
                optics_text_sys::optics_text_xrange { x0: 0.0, x1: 0.0 },
            );
        }
    }

    pub fn visual_move(&self, text: &str, byte: usize, forward: bool, style: &Style) -> usize {
        let s = style.to_sys();
        let opts = optics_text_sys::optics_text_visual_move_opts {
            utf8: text.as_ptr().cast(),
            len: text.len(),
            byte,
            forward,
            style: &s,
        };
        unsafe { optics_text_sys::optics_text_visual_move(self.raw, &opts) }
    }

    pub fn as_raw(&self) -> *mut optics_text_sys::optics_text_ctx {
        self.raw
    }
}

impl Drop for Text {
    fn drop(&mut self) {
        unsafe { optics_text_sys::optics_text_release(self.raw) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn engine() -> Option<Text> {
        Text::measure_only().ok()
    }

    fn style() -> Style {
        Style::new(17.0, 0xFFFFFFFF)
    }

    #[test]
    fn compact_releases_and_keeps_working() {
        let Some(engine) = engine() else { return };
        let st = style();
        let text = "the quick brown fox";
        let before = engine.measure(text, &st);
        engine.compact();
        let _x = engine.x_for_byte(text, 5, &st);
        let _x = engine.x_for_byte(text, 6, &st);
        engine.compact();
        let after = engine.measure(text, &st);
        assert_eq!(before, after, "compact must not change measure output");
    }

    /// Repeating a layout must hit the cache, not re-shape.
    ///
    /// This is the property a host's steady-state frame rests on: every label
    /// re-requests its own (string, style, width) tuple on every frame, so if
    /// that request missed, the frame would re-shape and re-allocate text it
    /// already laid out. The paragraph cache is bounded and LRU, so the test
    /// also states the part that is easy to get wrong: a working set inside the
    /// bound must be all hits on the second pass.
    #[test]
    fn repeating_a_layout_is_a_cache_hit() {
        let Some(engine) = engine() else { return };
        let st = style();
        let raw_style = st.to_sys();
        let mut lines = [optics_text_sys::optics_text_line::default(); 4];
        let mut layout = |text: &str| {
            let opts = optics_text_sys::optics_text_paragraph_layout_opts {
                paragraph: optics_text_sys::optics_text_paragraph_opts {
                    utf8: text.as_ptr().cast(),
                    len: text.len(),
                    style: &raw_style,
                    max_width: 240.0,
                    line_height: 20.0,
                    line_gap: 0.0,
                    align: optics_text_sys::optics_text_align::OPTICS_TEXT_ALIGN_START,
                    max_lines: 4,
                    overflow: optics_text_sys::optics_text_overflow::OPTICS_TEXT_OVERFLOW_CLIP,
                    spans: std::ptr::null(),
                    span_count: 0,
                },
                lines: lines.as_mut_ptr(),
                line_capacity: u32::try_from(lines.len()).unwrap_or(0),
                runs: std::ptr::null_mut(),
                run_capacity: 0,
            };
            let mut out = optics_text_sys::optics_text_paragraph::default();
            assert_eq!(
                unsafe {
                    optics_text_sys::optics_text_paragraph_layout(engine.as_raw(), &opts, &mut out)
                },
                optics_text_sys::optics_gfx_result::OPTICS_GFX_OK
            );
        };

        // A dense page's worth of distinct strings: a table plus a sidebar.
        let page: Vec<String> = (0..300)
            .map(|index| format!("Row {index} — title"))
            .collect();
        for text in &page {
            layout(text);
        }
        let before = engine.stats();
        for text in &page {
            layout(text);
        }
        let after = engine.stats();

        assert_eq!(
            after.paragraph_misses,
            before.paragraph_misses,
            "a repeated working set of {} layouts re-shaped text",
            page.len()
        );
        assert_eq!(after.paragraph_evictions, before.paragraph_evictions);
        assert!(after.paragraph_hits > before.paragraph_hits);
        assert!(
            after.paragraph_cap as usize >= page.len(),
            "the cache must be able to hold a dense frame's working set"
        );
    }

    #[test]
    fn caret_calls_reuse_cached_layout() {
        let Some(engine) = engine() else { return };
        let st = style();
        let text = "hello world";
        let x5 = engine.x_for_byte(text, 5, &st);
        let x6 = engine.x_for_byte(text, 6, &st);
        let x5_again = engine.x_for_byte(text, 5, &st);
        assert!(x5 <= x6, "caret x must increase with byte for LTR");
        assert_eq!(x5, x5_again, "cache hit must return identical x");
    }
}
