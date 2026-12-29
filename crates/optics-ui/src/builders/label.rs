use super::{fill_box, finite_pos};
use crate::{Align, Color, FontFamily, Frame, Response, Style, TextOverflow, cstr, sys};

/// One styled piece of rich text (ADR-0204): its text and how it differs
/// from the label it belongs to. Unset fields inherit the label's style.
#[derive(Debug, Clone, Copy, Default)]
pub struct TextSpan<'a> {
    pub text: &'a str,
    /// Logical px; `0.0` = the label's size.
    pub size: f32,
    /// CSS weight; `0.0` = the label's weight.
    pub weight: f32,
    /// `TRANSPARENT` = the label's foreground.
    pub color: Color,
    /// Fill behind the run's line box (code chips, highlights); `TRANSPARENT` = none.
    pub background: Color,
    /// `None` = the frame's family.
    pub family: Option<FontFamily>,
    pub italic: bool,
    /// Draw a baseline-aligned underline (IME preedit, links, emphasis).
    pub underline: bool,
    /// Draw a line through the vertical midpoint of the glyphs.
    pub strikethrough: bool,
    /// Opt this span into per-span hover/click hit-testing and pointer cursor.
    pub interactive: bool,
}

/// Interaction result for a rich-text label built with [`LabelBuilder::show_spans`].
#[derive(Debug, Clone, Copy, Default)]
pub struct SpanHit {
    pub response: Response,
    /// Index of the hovered `interactive` span, if any.
    pub hovered_span: Option<usize>,
    /// Index of the clicked `interactive` span this frame, if any.
    pub clicked_span: Option<usize>,
}

impl<'a> TextSpan<'a> {
    pub fn new(text: &'a str) -> Self {
        Self {
            text,
            ..Self::default()
        }
    }
    pub fn bold(mut self) -> Self {
        self.weight = 700.0;
        self
    }
    pub fn weight(mut self, weight: f32) -> Self {
        self.weight = weight;
        self
    }
    pub fn italic(mut self) -> Self {
        self.italic = true;
        self
    }
    pub fn underline(mut self) -> Self {
        self.underline = true;
        self
    }
    pub fn strikethrough(mut self) -> Self {
        self.strikethrough = true;
        self
    }
    pub fn interactive(mut self) -> Self {
        self.interactive = true;
        self
    }
    pub fn mono(mut self) -> Self {
        self.family = Some(FontFamily::Mono);
        self
    }
    pub fn family(mut self, family: FontFamily) -> Self {
        self.family = Some(family);
        self
    }
    pub fn size(mut self, px: f32) -> Self {
        self.size = px;
        self
    }
    pub fn color(mut self, color: Color) -> Self {
        self.color = color;
        self
    }
    pub fn background(mut self, color: Color) -> Self {
        self.background = color;
        self
    }
}

/// Fluent builder for `optics_ui_label`: plain text from
/// [`Frame::text`], or styled spans from [`Frame::rich_text`].
pub struct LabelBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    text: std::borrow::Cow<'a, str>,
    spans: Vec<sys::optics_ui_text_span>,
    id: Option<&'a str>,
    tooltip: Option<&'a str>,
    style: Option<Style>,
    box_: sys::optics_ui_box,
    size: f32,
    weight: f32,
    line_gap: f32,
    family: Option<FontFamily>,
    wrap: bool,
    align: Align,
    overflow: TextOverflow,
    justify: bool,
}

impl<'a, 'frame> LabelBuilder<'a, 'frame> {
    pub(crate) fn new(frame: &'a mut Frame<'frame>, text: &'a str) -> Self {
        Self::with_text(frame, std::borrow::Cow::Borrowed(text), Vec::new())
    }

    /// Concatenate `spans` into one text with a span table over it.
    pub(crate) fn rich(frame: &'a mut Frame<'frame>, spans: &[TextSpan<'_>]) -> Self {
        let mut text = String::with_capacity(spans.iter().map(|s| s.text.len()).sum());
        let mut table = Vec::with_capacity(spans.len());
        for span in spans {
            text.push_str(span.text);
            table.push(sys::optics_ui_text_span {
                byte_end: text.len(),
                size: finite_pos(span.size),
                weight: finite_pos(span.weight),
                color: span.color.raw(),
                background: span.background.raw(),
                family: span.family.map_or(
                    sys::optics_ui_text_family::OPTICS_UI_TEXT_FAMILY_DEFAULT,
                    FontFamily::raw,
                ),
                italic: span.italic,
                underline: span.underline,
                strikethrough: span.strikethrough,
                interactive: span.interactive,
            });
        }
        Self::with_text(frame, std::borrow::Cow::Owned(text), table)
    }

    fn with_text(
        frame: &'a mut Frame<'frame>,
        text: std::borrow::Cow<'a, str>,
        spans: Vec<sys::optics_ui_text_span>,
    ) -> Self {
        Self {
            frame,
            text,
            spans,
            id: None,
            tooltip: None,
            style: None,
            box_: sys::optics_ui_box::default(),
            size: 0.0,
            weight: 0.0,
            line_gap: 0.0,
            family: None,
            wrap: false,
            align: Align::Start,
            overflow: TextOverflow::Clip,
            justify: false,
        }
    }

    #[inline]
    pub fn id(mut self, id: &'a str) -> Self {
        self.id = Some(id);
        self
    }

    #[inline]
    pub fn tooltip(mut self, tip: &'a str) -> Self {
        self.tooltip = Some(tip);
        self
    }

    #[inline]
    pub fn size(mut self, px: f32) -> Self {
        self.size = finite_pos(px);
        self
    }

    #[inline]
    pub fn weight(mut self, w: f32) -> Self {
        self.weight = finite_pos(w);
        self
    }

    /// Extra inter-line leading in logical px (scaled with text scale; `<= 0`
    /// keeps the engine default).
    #[inline]
    pub fn line_gap(mut self, px: f32) -> Self {
        self.line_gap = finite_pos(px);
        self
    }

    /// Select a built-in or custom-registered [`FontFamily`] for this text run (ADR-0208).
    #[inline]
    pub fn family(mut self, family: FontFamily) -> Self {
        self.family = Some(family);
        self
    }

    #[inline]
    pub fn color(mut self, c: Color) -> Self {
        let st = self.style.unwrap_or_default().with_fg(c).with_padding(0.0);
        self.style = Some(st);
        self
    }

    #[inline]
    pub fn style(mut self, style: Style) -> Self {
        self.style = Some(self.style.map_or(style, |base| base.merge(style)));
        self
    }

    #[inline]
    pub fn wrap(mut self, enabled: bool) -> Self {
        self.wrap = enabled;
        self
    }

    #[inline]
    pub fn min_width(mut self, w: f32) -> Self {
        self.box_.min_width = finite_pos(w);
        self
    }

    #[inline]
    pub fn max_width(mut self, w: f32) -> Self {
        self.box_.max_width = finite_pos(w);
        self
    }

    #[inline]
    pub fn min_height(mut self, h: f32) -> Self {
        self.box_.min_height = finite_pos(h);
        self
    }

    #[inline]
    pub fn max_height(mut self, h: f32) -> Self {
        self.box_.max_height = finite_pos(h);
        self
    }

    #[inline]
    pub fn width(mut self, w: f32) -> Self {
        self.box_.width = finite_pos(w);
        self
    }

    #[inline]
    pub fn height(mut self, h: f32) -> Self {
        self.box_.height = finite_pos(h);
        self
    }

    #[inline]
    pub fn flex(mut self, grow: f32) -> Self {
        self.box_.flex = finite_pos(grow);
        self
    }

    #[inline]
    pub fn align(mut self, align: Align) -> Self {
        self.align = align;
        self
    }

    #[inline]
    pub fn ellipsis(mut self) -> Self {
        self.overflow = TextOverflow::Ellipsis;
        self
    }

    /// Justify wrapped lines at their break opportunities (ADR-0186).
    pub fn justify(mut self) -> Self {
        self.justify = true;
        self
    }

    pub fn show(self) -> Response {
        self.show_spans().response
    }

    /// Emit the label and return both its widget [`Response`] and any
    /// hovered/clicked `interactive` span index.
    pub fn show_spans(mut self) -> SpanHit {
        let prev_family = self.family.map(|fam| {
            let prev = self.frame.text_family();
            self.frame.set_text_family(fam);
            prev
        });
        let c_text = cstr(&self.text);
        let c_id = self.id.map(cstr);
        let c_tip = self.tooltip.map(cstr);
        fill_box(&mut self.box_, &c_id, &c_tip, self.style);
        let mut hovered_raw = u32::MAX;
        let mut clicked_raw = u32::MAX;
        let opts = sys::optics_ui_label_opts {
            box_: self.box_,
            text: c_text.as_ptr(),
            size: self.size,
            weight: self.weight,
            wrap: self.wrap,
            align: self.align.raw(),
            overflow: self.overflow.raw(),
            justify: self.justify,
            spans: if self.spans.is_empty() {
                std::ptr::null()
            } else {
                self.spans.as_ptr()
            },
            span_count: u32::try_from(self.spans.len()).unwrap_or(0),
            line_gap: self.line_gap,
            out_hovered_span: &mut hovered_raw,
            out_clicked_span: &mut clicked_raw,
        };
        let response =
            Response::from_raw(unsafe { sys::optics_ui_label(self.frame.as_raw(), &opts) });
        if let Some(prev) = prev_family {
            self.frame.set_text_family(prev);
        }
        SpanHit {
            response,
            hovered_span: (hovered_raw != u32::MAX).then_some(hovered_raw as usize),
            clicked_span: (clicked_raw != u32::MAX).then_some(clicked_raw as usize),
        }
    }
}
