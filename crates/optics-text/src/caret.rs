//! Map shaped clusters to extended graphemes without re-shaping substrings.

use std::cell::RefMut;

use unicode_segmentation::UnicodeSegmentation;

use super::{Style, Text, XRange, sys};
use sys::optics_text_caret_cell as Cell;

/// Reuse both buffers across queries. Only the native layout cache owns shaped
/// text, so scale, font, language and spacing changes need no Rust cache key.
#[derive(Default)]
pub(super) struct Carets {
    cells: Vec<Cell>,
    boundary: Vec<bool>,
}

enum Search {
    Nearest,
    Left,
    Right,
}

/// The exclusive end of the visual-left glyph mask and the start of the
/// visual-right mask, in logical draw coordinates. Ink may overlap.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct InkEdges {
    pub left: Option<f32>,
    pub right: Option<f32>,
}

impl Text {
    /// Query neighbouring foreground masks at the exact run draw origin.
    /// A missing neighbour, a blank or an interior cluster stop has no edge.
    /// For painting only. This does not move any insertion or hit-test stop.
    pub fn caret_ink(&self, text: &str, byte: usize, style: &Style, x: f32) -> InkEdges {
        let opts = sys::optics_text_caret_ink_opts {
            utf8: text.as_ptr().cast(),
            len: text.len(),
            byte,
            style: &style.to_sys(),
            x,
        };
        // SAFETY: text and style live through the call. C returns values by copy.
        let edges = unsafe { sys::optics_text_caret_ink(self.raw, &opts) };
        InkEdges {
            left: edges.has_left.then_some(edges.left),
            right: edges.has_right.then_some(edges.right),
        }
    }

    fn carets(&self, text: &str, style: &Style) -> RefMut<'_, Carets> {
        let mut map = self.carets.borrow_mut();
        // Every cluster starts at a distinct scalar, even with font fallback.
        map.cells.resize(text.chars().count(), Cell::default());
        let opts = sys::optics_text_caret_cells_opts {
            utf8: text.as_ptr().cast(),
            len: text.len(),
            style: &style.to_sys(),
            out: map.cells.as_mut_ptr(),
            max: map.cells.len(),
        };
        // SAFETY: all buffers live through the call and C writes at most max cells.
        let count = unsafe { sys::optics_text_caret_cells(self.raw, &opts) };
        map.cells.truncate(count);
        map.segment(text);
        map
    }

    /// Logical x of an insertion point. A byte inside an extended grapheme
    /// snaps to its start. In a ligature, each grapheme gets an equal share
    /// of the cluster advance. At a bidi join the following cell takes priority.
    pub fn x_for_byte(&self, text: &str, byte: usize, style: &Style) -> f32 {
        let map = self.carets(text, style);
        map.x(map.floor(byte))
    }

    /// Closest extended-grapheme boundary in visual space. Ties go right.
    pub fn byte_for_x(&self, text: &str, local_x: f32, style: &Style) -> usize {
        self.carets(text, style)
            .nearest(local_x, Search::Nearest, 0)
    }

    /// Move one distinct visual position right (forward) or left (backward).
    /// The outermost stops are sticky, including in right-to-left text.
    pub fn visual_move(&self, text: &str, byte: usize, forward: bool, style: &Style) -> usize {
        let map = self.carets(text, style);
        let byte = map.floor(byte);
        let direction = if forward { Search::Right } else { Search::Left };
        map.nearest(map.x(byte), direction, byte)
    }

    /// Visual spans for the logical range `[lo, hi)`. Nonempty selections
    /// expand to include any partially selected extended graphemes.
    pub fn selection_rects(&self, text: &str, lo: usize, hi: usize, style: &Style) -> Vec<XRange> {
        if lo >= hi || lo >= text.len() {
            return Vec::new();
        }
        let map = self.carets(text, style);
        map.selection(map.floor(lo), map.ceil(hi))
    }
}

impl Carets {
    fn segment(&mut self, text: &str) {
        // A byte-indexed map permits linear traversal even for reordered runs.
        let simple = text.is_ascii() && !text.as_bytes().contains(&b'\r');
        self.boundary.clear();
        self.boundary.resize(text.len() + 1, simple);
        if !simple {
            for (byte, _) in text.grapheme_indices(true) {
                self.boundary[byte] = true;
            }
            self.boundary[text.len()] = true;
        }
    }

    fn floor(&self, byte: usize) -> usize {
        let mut byte = byte.min(self.boundary.len() - 1);
        while !self.boundary[byte] {
            byte -= 1;
        }
        byte
    }

    fn ceil(&self, byte: usize) -> usize {
        let mut byte = byte.min(self.boundary.len() - 1);
        while !self.boundary[byte] {
            byte += 1;
        }
        byte
    }

    fn interior(&self, cell: Cell) -> impl Iterator<Item = usize> + Clone + '_ {
        (cell.byte + 1..cell.end).filter(|&byte| self.boundary[byte])
    }

    fn edge(&self, cell: Cell, byte: usize) -> f32 {
        if byte <= cell.byte {
            return cell.leading;
        }
        if byte >= cell.end {
            return cell.trailing;
        }
        let stops = self.interior(cell);
        let count = stops.clone().count() + 1;
        let index = stops.take_while(|&at| at <= byte).count();
        interpolate(cell, index, count)
    }

    fn x(&self, byte: usize) -> f32 {
        let end = byte == self.boundary.len() - 1;
        self.cells
            .iter()
            .find(|c| c.byte <= byte && (byte < c.end || (end && byte == c.end)))
            .map_or(0.0, |&c| self.edge(c, byte))
    }

    fn nearest(&self, x: f32, search: Search, fallback: usize) -> usize {
        let mut best = fallback;
        let mut distance = f32::INFINITY;
        let mut consider = |byte, stop: f32| {
            let dx = stop - x;
            match search {
                Search::Right if dx <= 0.0 => return,
                Search::Left if dx >= 0.0 => return,
                _ => {}
            }
            if dx.abs() < distance || (dx.abs() == distance && dx > 0.0) {
                distance = dx.abs();
                best = byte;
            }
        };
        let mut end = None;
        for &cell in &self.cells {
            // A single grapheme can have several fallback clusters. Suppress
            // their interior edges even if the glyphs have positive advances.
            if self.boundary[cell.byte] {
                consider(cell.byte, cell.leading);
            }
            if cell.end > cell.byte + 1 {
                let stops = self.interior(cell);
                let count = stops.clone().count() + 1;
                for (i, byte) in stops.enumerate() {
                    consider(byte, interpolate(cell, i + 1, count));
                }
            }
            if cell.end == self.boundary.len() - 1 {
                end = Some((cell.end, cell.trailing));
            }
        }
        if let Some((byte, stop)) = end {
            consider(byte, stop);
        }
        best
    }

    fn selection(&self, lo: usize, hi: usize) -> Vec<XRange> {
        let mut spans: Vec<XRange> = Vec::new();
        for &cell in &self.cells {
            if cell.end <= lo || cell.byte >= hi {
                continue;
            }
            // Clip each visual cell independently. Across bidi joins the next
            // logical stop can belong to a distant part of the line.
            let a = self.edge(cell, lo);
            let b = self.edge(cell, hi);
            let (x0, x1) = (a.min(b), a.max(b));
            match spans.last_mut() {
                Some(last) if last.x1 == x0 => last.x1 = x1,
                _ => spans.push(XRange { x0, x1 }),
            }
        }
        spans
    }
}

fn interpolate(cell: Cell, index: usize, count: usize) -> f32 {
    cell.leading + (cell.trailing - cell.leading) * (index as f32 / count as f32)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn map(text: &str, cells: Vec<Cell>) -> Carets {
        let mut map = Carets {
            cells,
            ..Default::default()
        };
        map.segment(text);
        map
    }

    fn cell(byte: usize, end: usize, leading: f32, trailing: f32) -> Cell {
        Cell {
            byte,
            end,
            leading,
            trailing,
        }
    }

    #[test]
    fn every_stop_in_a_long_ligature_is_reachable() {
        let map = map("abcdefgh", vec![cell(0, 8, 0., 80.)]);
        for byte in 0..=8 {
            let x = byte as f32 * 10.;
            assert_eq!(map.x(byte), x);
            assert_eq!(map.nearest(x, Search::Nearest, 0), byte);
            assert_eq!(map.nearest(x, Search::Right, byte), (byte + 1).min(8));
            assert_eq!(map.nearest(x, Search::Left, byte), byte.saturating_sub(1));
        }
        assert_eq!(map.nearest(35., Search::Nearest, 0), 4);
        assert_eq!(map.selection(3, 5), [XRange { x0: 30., x1: 50. }]);
    }

    #[test]
    fn rtl_partial_ligature_and_ltr_selection_keep_the_visual_gap() {
        // The Arabic lam-alef is one RTL cluster between two LTR cells.
        let map = map(
            "aلاb",
            vec![
                cell(0, 1, 0., 10.),
                cell(1, 5, 30., 10.),
                cell(5, 6, 30., 40.),
            ],
        );
        assert_eq!(map.x(1), 30.);
        assert_eq!(map.x(3), 20.);
        assert_eq!(map.nearest(30., Search::Left, 1), 3);
        assert_eq!(
            map.selection(0, 3),
            [XRange { x0: 0., x1: 10. }, XRange { x0: 20., x1: 30. }]
        );
        assert_eq!(map.selection(3, 5), [XRange { x0: 10., x1: 20. }]);
        assert_eq!(map.selection(0, 6), [XRange { x0: 0., x1: 40. }]);
    }

    #[test]
    fn fallback_clusters_within_one_grapheme_have_no_interior_hits() {
        for text in ["e\u{301}", "🇸🇬", "👩🏽‍💻", "👨‍👨‍👧‍👦", "\r\n"]
        {
            let cells: Vec<_> = text
                .char_indices()
                .enumerate()
                .map(|(i, (byte, ch))| cell(byte, byte + ch.len_utf8(), i as f32, (i + 1) as f32))
                .collect();
            let width = cells.len() as f32;
            let map = map(text, cells);
            for byte in 1..text.len() {
                assert_eq!(map.floor(byte), 0);
                assert_eq!(map.ceil(byte), text.len());
            }
            assert_eq!(map.nearest(width * 0.49, Search::Nearest, 0), 0);
            assert_eq!(map.nearest(width * 0.51, Search::Nearest, 0), text.len());
            assert_eq!(map.nearest(0., Search::Right, 0), text.len());
            assert_eq!(map.nearest(width, Search::Left, text.len()), 0);
        }
    }

    #[test]
    fn shaped_ltr_and_rtl_runs_share_stops_for_all_queries() {
        let text = Text::measure_only().unwrap();
        let style = Style::new(17., 0xffffffff);
        for scale in [1., 1.25, 2.] {
            text.set_scale(scale);
            for (line, rtl) in [
                ("fi", false),
                ("ffi", false),
                ("office", false),
                ("sfa题库", false),
                ("sfa 题库", false),
                ("אבג", true),
            ] {
                let width = text.measure(line, &style).width;
                if width == 0. {
                    continue;
                }
                let mut x = text.x_for_byte(line, 0, &style);
                for (lo, grapheme) in line.grapheme_indices(true) {
                    let hi = lo + grapheme.len();
                    let next = text.x_for_byte(line, hi, &style);
                    assert!(if rtl { next < x } else { next > x }, "{line} at {lo}");
                    assert_eq!(text.byte_for_x(line, x, &style), lo);
                    assert_eq!(text.visual_move(line, lo, !rtl, &style), hi);
                    assert_eq!(text.visual_move(line, hi, rtl, &style), lo);
                    assert_eq!(
                        text.selection_rects(line, lo, hi, &style),
                        [XRange {
                            x0: x.min(next),
                            x1: x.max(next)
                        }]
                    );
                    x = next;
                }
                assert_eq!(x, if rtl { 0. } else { width });
                assert_eq!(text.byte_for_x(line, x, &style), line.len());
                assert_eq!(text.visual_move(line, line.len(), !rtl, &style), line.len());
            }
        }
    }

    #[test]
    fn interior_and_out_of_range_bytes_are_safe() {
        let text = Text::measure_only().unwrap();
        let style = Style::new(17., 0xffffffff);
        for line in ["", "e\u{301}", "👩🏽‍💻", "🇨🇳"] {
            assert_eq!(
                text.x_for_byte(line, usize::MAX, &style),
                text.x_for_byte(line, line.len(), &style)
            );
            assert_eq!(text.visual_move(line, usize::MAX, true, &style), line.len());
            assert!(
                text.selection_rects(line, line.len(), usize::MAX, &style)
                    .is_empty()
            );
            assert!(text.selection_rects(line, 1, 1, &style).is_empty());
            for byte in 1..line.len() {
                assert_eq!(
                    text.x_for_byte(line, byte, &style),
                    text.x_for_byte(line, 0, &style)
                );
                assert_eq!(
                    text.selection_rects(line, byte, byte + 1, &style),
                    text.selection_rects(line, 0, line.len(), &style)
                );
            }
        }
    }
}
