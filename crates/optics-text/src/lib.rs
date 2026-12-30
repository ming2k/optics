//! Rust bindings for Optics text shaping, layout and glyph rendering.
//!
//! Use [`Text::measure_only`] for layout without a graphics device or
//! [`Text::new`] to render glyphs on an Optics device. The host handles
//! text input, editing commands and selection state.

#![deny(rust_2018_idioms)]

mod caret;
pub use caret::InkEdges;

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

/// One font face (TTF/OTF/TTC bytes) supplied to [`Text::register_font_family`].
#[derive(Debug, Clone, Copy)]
pub struct FontFaceDesc<'a> {
    /// Raw font file bytes; copied by the engine during registration.
    pub bytes: &'a [u8],
    /// Face index inside a TTC archive (`0` for single-face TTF/OTF files).
    pub face_index: u32,
    /// CSS weight (`100.0..=900.0`), or `0.0` to infer from the font's OS/2 table.
    pub weight: f32,
    /// `true` for italic / oblique faces.
    pub italic: bool,
}

impl<'a> FontFaceDesc<'a> {
    #[must_use]
    pub const fn new(bytes: &'a [u8]) -> Self {
        Self {
            bytes,
            face_index: 0,
            weight: 0.0,
            italic: false,
        }
    }

    #[must_use]
    pub const fn with_face_index(mut self, face_index: u32) -> Self {
        self.face_index = face_index;
        self
    }

    #[must_use]
    pub const fn with_weight(mut self, weight: f32) -> Self {
        self.weight = weight;
        self
    }

    #[must_use]
    pub const fn with_italic(mut self, italic: bool) -> Self {
        self.italic = italic;
        self
    }
}

/// How a run looks: size, weight, family, and straight sRGB colour.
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

/// Extra spacing in em, applied to proportional text at shaped cluster boundaries.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct SpacingPolicy {
    pub cjk_tracking_em: f32,
    pub latin_tracking_em: f32,
    pub interscript_gap_em: f32,
}

impl Default for SpacingPolicy {
    fn default() -> Self {
        Self {
            cjk_tracking_em: 0.,
            latin_tracking_em: 0.,
            interscript_gap_em: 0.25,
        }
    }
}

/// The shaping / layout / atlas context. One per device; thread-affine.
pub struct Text {
    raw: *mut optics_text_sys::optics_text_ctx,
    carets: std::cell::RefCell<caret::Carets>,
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
        Ok(Text {
            raw: out,
            carets: Default::default(),
        })
    }

    /// Change spacing before layout. A value outside 0..=1 leaves the
    /// entire policy unchanged. The built-in mono family keeps its defaults.
    pub fn set_spacing_policy(&self, policy: SpacingPolicy) {
        let policy = sys::optics_text_spacing_policy {
            cjk_tracking_em: policy.cjk_tracking_em,
            latin_tracking_em: policy.latin_tracking_em,
            interscript_gap_em: policy.interscript_gap_em,
        };
        // SAFETY: the context is live and C copies the three scalars.
        unsafe { sys::optics_text_set_spacing_policy(self.raw, &policy) }
    }

    /// Automatic spacing in logical pixels at a styled boundary. Supply
    /// the paragraph size and both adjoining font families in logical order.
    /// Include the line prefix so combining marks inherit their base.
    #[must_use]
    pub fn spacing(&self, line: &str, byte: usize, size_px: f32, families: [Family; 2]) -> f32 {
        let opts = sys::optics_text_spacing_opts {
            utf8: line.as_ptr().cast(),
            len: line.len(),
            byte,
            size_px,
            left_family: families[0],
            right_family: families[1],
        };
        // SAFETY: C checks the offset and borrows the string only during this call.
        unsafe { sys::optics_text_spacing(self.raw, &opts) }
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

    /// Register a custom typeface family from in-memory TTF/OTF/TTC bytes
    /// (ADR-0208, ADR-0228). `fallback` may be a built-in family or any live
    /// custom family previously registered on this context.
    pub fn register_font_family(
        &self,
        faces: &[FontFaceDesc<'_>],
        fallback: Family,
    ) -> Result<Family, Error> {
        if faces.is_empty() {
            check(optics_text_sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_ARGUMENT)?;
        }
        let raw_faces: Vec<optics_text_sys::optics_text_font_face_desc> = faces
            .iter()
            .map(|f| optics_text_sys::optics_text_font_face_desc {
                bytes: f.bytes.as_ptr(),
                size: f.bytes.len(),
                face_index: f.face_index,
                weight: f.weight,
                italic: f.italic,
            })
            .collect();
        let desc = optics_text_sys::optics_text_font_family_desc {
            faces: raw_faces.as_ptr(),
            face_count: raw_faces.len(),
            fallback,
        };
        let mut out = Family::OPTICS_TEXT_FAMILY_DEFAULT;
        // SAFETY: `self.raw` is live and `raw_faces` outlives the synchronous FFI call.
        check(unsafe {
            optics_text_sys::optics_text_register_font_family(self.raw, &desc, &mut out)
        })?;
        Ok(out)
    }

    /// Convenience wrapper around [`Self::register_font_family`] for a single face.
    pub fn register_font(&self, bytes: &[u8], fallback: Family) -> Result<Family, Error> {
        self.register_font_family(&[FontFaceDesc::new(bytes)], fallback)
    }

    /// Unregister a custom typeface family and release its font bytes and slot
    /// resources (ADR-0228). Passing a built-in or stale handle is a no-op.
    pub fn unregister_font_family(&self, family: Family) {
        // SAFETY: `self.raw` is live; `family` is a value type.
        unsafe { optics_text_sys::optics_text_unregister_font_family(self.raw, family) };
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
        self.carets.take();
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

    fn synth_ttf(codepoint: u16, advance: u16) -> Vec<u8> {
        fn push_u16(out: &mut Vec<u8>, v: u16) {
            out.extend_from_slice(&v.to_be_bytes());
        }
        fn push_i16(out: &mut Vec<u8>, v: i16) {
            out.extend_from_slice(&v.to_be_bytes());
        }
        fn push_u32(out: &mut Vec<u8>, v: u32) {
            out.extend_from_slice(&v.to_be_bytes());
        }

        // 1. OS/2 (78 bytes, version 0)
        let mut os2 = Vec::new();
        push_u16(&mut os2, 0); // version
        push_i16(&mut os2, advance as i16); // xAvgCharWidth
        push_u16(&mut os2, 400); // usWeightClass
        push_u16(&mut os2, 5); // usWidthClass
        push_u16(&mut os2, 0); // fsType
        for _ in 0..11 {
            push_i16(&mut os2, 0);
        }
        os2.extend_from_slice(&[0u8; 10]); // panose
        for _ in 0..4 {
            push_u32(&mut os2, 0);
        }
        os2.extend_from_slice(b"OPT "); // achVendID
        push_u16(&mut os2, 0x0040); // fsSelection = REGULAR
        push_u16(&mut os2, codepoint); // usFirstCharIndex
        push_u16(&mut os2, codepoint); // usLastCharIndex
        push_i16(&mut os2, 800); // sTypoAscender
        push_i16(&mut os2, -200); // sTypoDescender
        push_i16(&mut os2, 0); // sTypoLineGap
        push_u16(&mut os2, 800); // usWinAscent
        push_u16(&mut os2, 200); // usWinDescent

        // 2. cmap (format 4, single codepoint -> gid 1)
        let mut cmap = Vec::new();
        push_u16(&mut cmap, 0); // version
        push_u16(&mut cmap, 1); // numTables
        push_u16(&mut cmap, 3); // platformID = Windows
        push_u16(&mut cmap, 1); // encodingID = Unicode BMP
        push_u32(&mut cmap, 12); // offset
        push_u16(&mut cmap, 4); // format = 4
        push_u16(&mut cmap, 32); // length
        push_u16(&mut cmap, 0); // language
        push_u16(&mut cmap, 4); // segCountX2 = 2 * 2
        push_u16(&mut cmap, 4); // searchRange
        push_u16(&mut cmap, 1); // entrySelector
        push_u16(&mut cmap, 0); // rangeShift
        push_u16(&mut cmap, codepoint); // endCode[0]
        push_u16(&mut cmap, 0xFFFF); // endCode[1]
        push_u16(&mut cmap, 0); // reservedPad
        push_u16(&mut cmap, codepoint); // startCode[0]
        push_u16(&mut cmap, 0xFFFF); // startCode[1]
        push_i16(&mut cmap, 1i16.wrapping_sub(codepoint as i16)); // idDelta[0]
        push_i16(&mut cmap, 1); // idDelta[1]
        push_u16(&mut cmap, 0); // idRangeOffset[0]
        push_u16(&mut cmap, 0); // idRangeOffset[1]

        // 3. glyf (gid 0 empty, gid 1 simple 4-point rectangle 34 bytes)
        let mut glyf = Vec::new();
        push_i16(&mut glyf, 1); // numberOfContours
        push_i16(&mut glyf, 0); // xMin
        push_i16(&mut glyf, 0); // yMin
        push_i16(&mut glyf, advance as i16); // xMax
        push_i16(&mut glyf, 700); // yMax
        push_u16(&mut glyf, 3); // endPtsOfContours[0]
        push_u16(&mut glyf, 0); // instructionLength
        glyf.extend_from_slice(&[0x01, 0x01, 0x01, 0x01]); // flags: on-curve, 16-bit dx/dy
        push_i16(&mut glyf, 0);
        push_i16(&mut glyf, advance as i16);
        push_i16(&mut glyf, 0);
        push_i16(&mut glyf, -(advance as i16));
        push_i16(&mut glyf, 0);
        push_i16(&mut glyf, 0);
        push_i16(&mut glyf, 700);
        push_i16(&mut glyf, 0);
        let glyf_words = (glyf.len() / 2) as u16;

        // 4. head (54 bytes)
        let mut head = Vec::new();
        push_u32(&mut head, 0x0001_0000); // version
        push_u32(&mut head, 0x0001_0000); // fontRevision
        push_u32(&mut head, 0); // checkSumAdjustment
        push_u32(&mut head, 0x5F0F_3CF5); // magicNumber
        push_u16(&mut head, 0x000B); // flags
        push_u16(&mut head, 1000); // unitsPerEm
        head.extend_from_slice(&[0u8; 16]); // created + modified
        push_i16(&mut head, 0); // xMin
        push_i16(&mut head, -200); // yMin
        push_i16(&mut head, advance as i16); // xMax
        push_i16(&mut head, 800); // yMax
        push_u16(&mut head, 0); // macStyle
        push_u16(&mut head, 8); // lowestRecPPEM
        push_i16(&mut head, 2); // fontDirectionHint
        push_i16(&mut head, 0); // indexToLocFormat = short (uint16 / 2)
        push_i16(&mut head, 0); // glyphDataFormat

        // 5. hhea (36 bytes)
        let mut hhea = Vec::new();
        push_u32(&mut hhea, 0x0001_0000);
        push_i16(&mut hhea, 800);
        push_i16(&mut hhea, -200);
        push_i16(&mut hhea, 0);
        push_u16(&mut hhea, advance);
        push_i16(&mut hhea, 0);
        push_i16(&mut hhea, 0);
        push_i16(&mut hhea, advance as i16);
        push_i16(&mut hhea, 1);
        push_i16(&mut hhea, 0);
        push_i16(&mut hhea, 0);
        for _ in 0..4 {
            push_i16(&mut hhea, 0);
        }
        push_i16(&mut hhea, 0);
        push_u16(&mut hhea, 2); // numberOfHMetrics

        // 6. hmtx (2 entries)
        let mut hmtx = Vec::new();
        push_u16(&mut hmtx, 600);
        push_i16(&mut hmtx, 0);
        push_u16(&mut hmtx, advance);
        push_i16(&mut hmtx, 0);

        // 7. loca (3 short offsets)
        let mut loca = Vec::new();
        push_u16(&mut loca, 0);
        push_u16(&mut loca, 0);
        push_u16(&mut loca, glyf_words);

        // 8. maxp (32 bytes, version 1.0)
        let mut maxp = Vec::new();
        push_u32(&mut maxp, 0x0001_0000);
        push_u16(&mut maxp, 2); // numGlyphs
        push_u16(&mut maxp, 4); // maxPoints
        push_u16(&mut maxp, 1); // maxContours
        for _ in 0..11 {
            push_u16(&mut maxp, 0);
        }

        // 9. name (6 bytes)
        let mut name = Vec::new();
        push_u16(&mut name, 0);
        push_u16(&mut name, 0);
        push_u16(&mut name, 6);

        // 10. post (32 bytes, version 3.0)
        let mut post = Vec::new();
        push_u32(&mut post, 0x0003_0000);
        post.extend_from_slice(&[0u8; 28]);

        let tables: [([u8; 4], Vec<u8>); 10] = [
            (*b"OS/2", os2),
            (*b"cmap", cmap),
            (*b"glyf", glyf),
            (*b"head", head),
            (*b"hhea", hhea),
            (*b"hmtx", hmtx),
            (*b"loca", loca),
            (*b"maxp", maxp),
            (*b"name", name),
            (*b"post", post),
        ];

        let mut out = Vec::new();
        push_u32(&mut out, 0x0001_0000); // sfntVersion
        push_u16(&mut out, tables.len() as u16);
        push_u16(&mut out, 128); // searchRange
        push_u16(&mut out, 3); // entrySelector
        push_u16(&mut out, 32); // rangeShift

        let mut offset = 12 + tables.len() * 16;
        for (tag, data) in &tables {
            out.extend_from_slice(tag);
            push_u32(&mut out, 0); // checksum (not checked by FreeType)
            push_u32(&mut out, offset as u32);
            push_u32(&mut out, data.len() as u32);
            offset += (data.len() + 3) & !3;
        }
        for (_, data) in &tables {
            out.extend_from_slice(data);
            while out.len() % 4 != 0 {
                out.push(0);
            }
        }
        out
    }

    #[test]
    fn custom_fallback_chain_and_unregister_splice_precisely() {
        let Some(engine) = engine() else { return };
        let font_a = synth_ttf(b'A' as u16, 500);
        let font_wide = synth_ttf(0xE001, 2000);
        let font_narrow = synth_ttf(0xE001, 400);

        let c = engine
            .register_font(&font_narrow, Family::OPTICS_TEXT_FAMILY_SANS)
            .expect("register tail");
        let b = engine
            .register_font(&font_wide, c)
            .expect("register middle");
        let a = engine.register_font(&font_a, b).expect("register head");

        let px = 100.0;
        let st = Style::new(px, 0xFFFFFFFF).with_family(a);
        // 'A' (0.5 em = 50px) + U+E001 from B (2.0 em = 200px) = 250px.
        let m_chain = engine.measure("A\u{E001}", &st);
        assert!(
            (m_chain.width - 250.0).abs() < 2.0,
            "expected ~250px from A -> B(2000), got {}",
            m_chain.width
        );

        // Unregister B: A splices cleanly to C (0.4 em = 40px) => 50 + 40 = 90px.
        engine.unregister_font_family(b);
        let m_spliced = engine.measure("A\u{E001}", &st);
        assert!(
            (m_spliced.width - 90.0).abs() < 2.0,
            "expected ~90px from spliced A -> C(400), got {}",
            m_spliced.width
        );

        // Stale handle B is rejected as fallback.
        assert!(engine.register_font(&font_a, b).is_err());

        engine.unregister_font_family(c);
        engine.unregister_font_family(a);
    }

    #[test]
    fn caret_ink_is_local_to_the_immediate_neighbours() {
        let Some(engine) = engine() else { return };
        let st = style();
        for scale in [1., 1.25, 1.5, 2.] {
            engine.set_scale(scale);
            let text = "sfa题";
            let x = engine.x_for_byte(text, 3, &st);
            let edges = engine.caret_ink(text, 3, &st, 5.25);
            assert!(edges.left.unwrap() <= 5.25 + x);
            assert!(edges.right.unwrap() >= 5.25 + x);
            assert_eq!(engine.caret_ink("a  b", 2, &st, 0.), InkEdges::default());
            assert_eq!(engine.caret_ink(text, 4, &st, 0.), InkEdges::default());
            assert_eq!(engine.x_for_byte(text, 3, &st), x);
        }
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
