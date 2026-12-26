use crate::{A11yRole, sys};

/// Semantic UI interaction feedback kind (ADR-0213).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FeedbackKind {
    HoverEnter,
    Press,
    Click,
    SecondaryClick,
    ToggleOn,
    ToggleOff,
    ValueChange,
    FocusMove,
    Submit,
    Rejected,
    Custom,
}

impl FeedbackKind {
    #[must_use]
    pub fn from_raw(raw: sys::optics_ui_feedback_kind) -> Option<Self> {
        use sys::optics_ui_feedback_kind as K;
        match raw {
            K::OPTICS_UI_FEEDBACK_HOVER_ENTER => Some(Self::HoverEnter),
            K::OPTICS_UI_FEEDBACK_PRESS => Some(Self::Press),
            K::OPTICS_UI_FEEDBACK_CLICK => Some(Self::Click),
            K::OPTICS_UI_FEEDBACK_SECONDARY_CLICK => Some(Self::SecondaryClick),
            K::OPTICS_UI_FEEDBACK_TOGGLE_ON => Some(Self::ToggleOn),
            K::OPTICS_UI_FEEDBACK_TOGGLE_OFF => Some(Self::ToggleOff),
            K::OPTICS_UI_FEEDBACK_VALUE_CHANGE => Some(Self::ValueChange),
            K::OPTICS_UI_FEEDBACK_FOCUS_MOVE => Some(Self::FocusMove),
            K::OPTICS_UI_FEEDBACK_SUBMIT => Some(Self::Submit),
            K::OPTICS_UI_FEEDBACK_REJECTED => Some(Self::Rejected),
            K::OPTICS_UI_FEEDBACK_CUSTOM => Some(Self::Custom),
            _ => None,
        }
    }

    #[must_use]
    pub fn to_raw(self) -> sys::optics_ui_feedback_kind {
        use sys::optics_ui_feedback_kind as K;
        match self {
            Self::HoverEnter => K::OPTICS_UI_FEEDBACK_HOVER_ENTER,
            Self::Press => K::OPTICS_UI_FEEDBACK_PRESS,
            Self::Click => K::OPTICS_UI_FEEDBACK_CLICK,
            Self::SecondaryClick => K::OPTICS_UI_FEEDBACK_SECONDARY_CLICK,
            Self::ToggleOn => K::OPTICS_UI_FEEDBACK_TOGGLE_ON,
            Self::ToggleOff => K::OPTICS_UI_FEEDBACK_TOGGLE_OFF,
            Self::ValueChange => K::OPTICS_UI_FEEDBACK_VALUE_CHANGE,
            Self::FocusMove => K::OPTICS_UI_FEEDBACK_FOCUS_MOVE,
            Self::Submit => K::OPTICS_UI_FEEDBACK_SUBMIT,
            Self::Rejected => K::OPTICS_UI_FEEDBACK_REJECTED,
            Self::Custom => K::OPTICS_UI_FEEDBACK_CUSTOM,
        }
    }
}

/// One semantic interaction feedback event drained from `ui` (ADR-0213).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct FeedbackEvent {
    pub kind: FeedbackKind,
    pub id: u64,
    pub role: A11yRole,
    pub tag: u32,
    pub value: f32,
}

impl FeedbackEvent {
    /// Construct a caller-defined custom feedback cue (`FeedbackKind::Custom`).
    #[must_use]
    pub fn custom(tag: u32, value: f32) -> Self {
        Self {
            kind: FeedbackKind::Custom,
            id: 0,
            role: A11yRole::None,
            tag,
            value,
        }
    }

    #[must_use]
    pub fn from_raw(raw: sys::optics_ui_feedback_event) -> Self {
        Self {
            kind: FeedbackKind::from_raw(raw.kind).unwrap_or(FeedbackKind::Custom),
            id: raw.id,
            role: A11yRole::from_raw(raw.role),
            tag: raw.tag,
            value: raw.value,
        }
    }
}
