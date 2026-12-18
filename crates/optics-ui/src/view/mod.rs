//! Declarative Retained View Tree.
//!
//! A tree of long-lived persistent view nodes that:
//!   - Is built ONCE during initial declaration.
//!   - Holds exact bindings to Signals (Fine-grained).
//!   - Directly triggers minimal layout/paint passes without traversing clean subtrees.

use std::cell::RefCell;
use std::rc::Rc;

use crate::reactive::{EffectHandle, SignalVersion, create_effect_scoped};
use crate::{Frame, Insets, LayoutOpts};

/// A persistent node in the declarative retained UI tree.
pub trait View: 'static {
    /// Render/reconcile this node against the immediate engine frame.
    fn render(&self, frame: &mut Frame<'_>);
}

/// A container view holding a list of child views in a vertical column.
pub struct VStack {
    children: Vec<Box<dyn View>>,
    gap: f32,
    padding: Insets,
}

impl Default for VStack {
    fn default() -> Self {
        Self::new()
    }
}

impl VStack {
    pub fn new() -> Self {
        Self {
            children: Vec::new(),
            gap: 4.0,
            padding: Insets::all(0.0),
        }
    }

    pub fn gap(mut self, gap: f32) -> Self {
        self.gap = gap;
        self
    }

    /// Inner padding. Accepts `f32` (uniform), `(f32, f32)` `(h, v)`,
    /// `[f32; 4]` `[t, r, b, l]`, or [`Insets`].
    pub fn padding(mut self, padding: impl Into<Insets>) -> Self {
        self.padding = padding.into();
        self
    }

    pub fn child(mut self, child: impl View) -> Self {
        self.children.push(Box::new(child));
        self
    }
}

impl View for VStack {
    fn render(&self, frame: &mut Frame<'_>) {
        let opts = LayoutOpts {
            gap: self.gap,
            padding: self.padding,
            ..Default::default()
        };
        frame.column().with_opts(&opts).show(|frame| {
            for child in &self.children {
                child.render(frame);
            }
        });
    }
}

/// A container view holding a list of child views in a horizontal row.
pub struct HStack {
    children: Vec<Box<dyn View>>,
    gap: f32,
    padding: Insets,
}

impl Default for HStack {
    fn default() -> Self {
        Self::new()
    }
}

impl HStack {
    pub fn new() -> Self {
        Self {
            children: Vec::new(),
            gap: 6.0,
            padding: Insets::all(0.0),
        }
    }

    pub fn gap(mut self, gap: f32) -> Self {
        self.gap = gap;
        self
    }

    /// Inner padding. Accepts `f32` (uniform), `(f32, f32)` `(h, v)`,
    /// `[f32; 4]` `[t, r, b, l]`, or [`Insets`].
    pub fn padding(mut self, padding: impl Into<Insets>) -> Self {
        self.padding = padding.into();
        self
    }

    pub fn child(mut self, child: impl View) -> Self {
        self.children.push(Box::new(child));
        self
    }
}

impl View for HStack {
    fn render(&self, frame: &mut Frame<'_>) {
        let opts = LayoutOpts {
            gap: self.gap,
            padding: self.padding,
            ..Default::default()
        };
        frame.row().with_opts(&opts).show(|frame| {
            for child in &self.children {
                child.render(frame);
            }
        });
    }
}

/// A reactive label whose text is directly driven by a Signal or closure.
pub struct ReactiveLabel {
    _text_compute: Rc<dyn Fn() -> String>,
    cached_text: Rc<RefCell<String>>,
    _effect: EffectHandle,
}

impl ReactiveLabel {
    pub fn new(compute: impl Fn() -> String + 'static) -> Self {
        let compute_rc = Rc::new(compute);
        let initial = compute_rc();
        let cached = Rc::new(RefCell::new(initial));

        let cached_clone = Rc::clone(&cached);
        let compute_clone = compute_rc.clone();

        let effect = create_effect_scoped(move || {
            let new_text = compute_clone();
            *cached_clone.borrow_mut() = new_text;
        });

        Self {
            _text_compute: compute_rc,
            cached_text: cached,
            _effect: effect,
        }
    }

    /// Current cached text string rendered by this label.
    #[must_use]
    pub fn current_text(&self) -> String {
        self.cached_text.borrow().clone()
    }
}

impl View for ReactiveLabel {
    fn render(&self, frame: &mut Frame<'_>) {
        let text = self.cached_text.borrow();
        frame.label(&text);
    }
}

/// A button view with a reactive or static label and an on_click handler.
pub struct ReactiveButton {
    label: String,
    on_click: Box<dyn Fn()>,
}

impl ReactiveButton {
    pub fn new(label: impl Into<String>, on_click: impl Fn() + 'static) -> Self {
        Self {
            label: label.into(),
            on_click: Box::new(on_click),
        }
    }
}

impl View for ReactiveButton {
    fn render(&self, frame: &mut Frame<'_>) {
        if frame.button(&self.label) {
            (self.on_click)();
        }
    }
}

/// A memoized subtree view that skips traversing `inner` whenever `version`
/// returns the same value as the previous capture (via [`Frame::memo`]).
pub struct MemoView {
    id: String,
    version: Box<dyn Fn() -> u64>,
    inner: Box<dyn View>,
}

impl MemoView {
    pub fn new(
        id: impl Into<String>,
        version: impl Fn() -> u64 + 'static,
        inner: impl View,
    ) -> Self {
        Self {
            id: id.into(),
            version: Box::new(version),
            inner: Box::new(inner),
        }
    }

    /// Automatically track a list of reactive [`SignalVersion`] handles and
    /// invalidate the memoized subtree whenever any dependency mutates.
    pub fn reactive(id: impl Into<String>, deps: Vec<SignalVersion>, inner: impl View) -> Self {
        Self::new(
            id,
            move || {
                let mut h: u64 = 14695981039346656037;
                for dep in &deps {
                    for b in dep.get().to_le_bytes() {
                        h ^= u64::from(b);
                        h = h.wrapping_mul(1099511628211);
                    }
                }
                h
            },
            inner,
        )
    }
}

impl View for MemoView {
    fn render(&self, frame: &mut Frame<'_>) {
        let ver = (self.version)();
        let _ = frame.memo(&self.id, ver, |f| {
            self.inner.render(f);
        });
    }
}

/// Factory functions for concise declarative tree construction.
pub fn v_stack() -> VStack {
    VStack::new()
}

pub fn h_stack() -> HStack {
    HStack::new()
}

pub fn dyn_label(compute: impl Fn() -> String + 'static) -> ReactiveLabel {
    ReactiveLabel::new(compute)
}

pub fn dyn_button(label: impl Into<String>, on_click: impl Fn() + 'static) -> ReactiveButton {
    ReactiveButton::new(label, on_click)
}

pub fn memo_view(
    id: impl Into<String>,
    version: impl Fn() -> u64 + 'static,
    inner: impl View,
) -> MemoView {
    MemoView::new(id, version, inner)
}

pub fn memo_view_reactive(
    id: impl Into<String>,
    deps: Vec<SignalVersion>,
    inner: impl View,
) -> MemoView {
    MemoView::reactive(id, deps, inner)
}
