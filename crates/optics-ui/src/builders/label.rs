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
    style: Option<Style>,
    box_: sys::optics_ui_box,
    size: f32,
    weight: f32,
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
            style: None,
            box_: sys::optics_ui_box::default(),
            size: 0.0,
            weight: 0.0,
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
    pub fn size(mut self, px: f32) -> Self {
        self.size = finite_pos(px);
        self
    }

    #[inline]
    pub fn weight(mut self, w: f32) -> Self {
        self.weight = finite_pos(w);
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
        self.style = Some(style);
        self
    }

    #[inline]
    pub fn wrap(mut self, enabled: bool) -> Self {
        self.wrap = enabled;
        self
    }

    #[inline]
    pub fn max_width(mut self, w: f32) -> Self {
        self.box_.max_width = finite_pos(w);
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

    pub fn show(mut self) -> Response {
        let prev_family = self.family.map(|fam| {
            let prev = self.frame.text_family();
            self.frame.set_text_family(fam);
            prev
        });
        let c_text = cstr(&self.text);
        let c_id = self.id.map(cstr);
        fill_box(&mut self.box_, &c_id, &None, self.style);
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
        };
        let resp = Response::from_raw(unsafe { sys::optics_ui_label(self.frame.as_raw(), &opts) });
        if let Some(prev) = prev_family {
            self.frame.set_text_family(prev);
        }
        resp
    }
}
