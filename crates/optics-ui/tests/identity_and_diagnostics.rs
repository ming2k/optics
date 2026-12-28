//! ADR-0203 / ADR-0204 through the safe wrapper: the identity rule, typed
//! frame diagnostics, layout parity, scroll anchoring, rich text and menus.

use optics_ui::patterns::{MenuItem, PopupMenu};
use optics_ui::{
    Align, Color, Icon, Input, LayoutOpts, Overflow, PlaceMode, PlaceOpts, Rect, ScrollAnchor,
    Style, TextSpan, Ui, key,
};

fn input() -> Input {
    Input::new((400.0, 300.0), 1.0 / 60.0)
}

/// One frame plus the host's present handshake (publish + activate), so the
/// next frame's responses carry this frame's geometry.
fn present<R>(ui: &mut Ui, input: &Input, body: impl FnOnce(&mut optics_ui::Frame<'_>) -> R) -> R {
    let r = ui.frame(input, body);
    let snapshot = ui.snapshot().expect("snapshot publishes");
    ui.activate(&snapshot).expect("snapshot activates");
    r
}

#[test]
fn label_less_and_content_siblings_never_collide() {
    let mut ui = Ui::headless().expect("headless ui");
    let input = input();
    ui.frame(&input, |f| {
        f.row().show(|f| {
            f.icon_button(Icon::ChevronLeft, false);
            f.icon_button(Icon::ChevronRight, false);
            f.separator();
            f.separator();
            f.label("same");
            f.label("same");
        });
    });
    let stats = ui.stats();
    assert_eq!(stats.duplicate_count, 0);
    assert!(stats.overflow.is_empty());
}

#[test]
fn equal_interactive_labels_collide_and_are_reported() {
    let mut ui = Ui::headless().expect("headless ui");
    let input = input();
    ui.frame(&input, |f| {
        f.button("Save");
        f.button("Save");
    });
    let stats = ui.stats();
    assert_eq!(stats.duplicate_count, 1);
    assert_ne!(stats.duplicate_id, 0);
    assert_ne!(stats.duplicate_parent_id, 0);
}

#[test]
fn overflow_is_typed() {
    let mut ui = Ui::headless().expect("headless ui");
    let input = input();
    ui.frame(&input, |f| {
        for _ in 0..20 {
            f.push_style(Style::new().with_bg(Color::rgb(1, 2, 3)));
        }
        f.label("deep");
        for _ in 0..20 {
            f.pop_style();
        }
    });
    let overflow = ui.stats().overflow;
    assert!(overflow.contains(Overflow::STYLE_STACK));
    assert!(!overflow.contains(Overflow::ARENA));
}

#[test]
fn main_axis_align_centres_children() {
    let mut ui = Ui::headless().expect("headless ui");
    let input = input();
    let mut rect = Rect::default();
    for _ in 0..2 {
        present(&mut ui, &input, |f| {
            f.row()
                .width(200.0)
                .height(40.0)
                .align(Align::Center)
                .show(|f| {
                    rect = f.action("x").size(40.0, 20.0).show().rect;
                });
        });
    }
    assert!((rect.x - 80.0).abs() < 0.5, "centred x, got {}", rect.x);
}

#[test]
fn place_takes_layout_style_and_geometry() {
    let mut ui = Ui::headless().expect("headless ui");
    let input = input();
    let opts = PlaceOpts {
        mode: PlaceMode::Exact,
        rect: Rect {
            x: 10.0,
            y: 10.0,
            w: 50.0,
            h: 20.0,
        },
        layout: LayoutOpts {
            width: 120.0,
            bg: Color::rgb(10, 20, 30),
            ..LayoutOpts::default()
        },
        ..PlaceOpts::default()
    };
    // The placed container stretches its children across its own width,
    // which comes from `layout.width`.
    let mut row = Rect::default();
    for _ in 0..3 {
        present(&mut ui, &input, |f| {
            f.place_open("panel");
            f.place("panel", &opts, |f| row = f.item("row").show().rect);
        });
    }
    assert!(
        (row.w - 120.0).abs() < 0.5,
        "width from layout, got {}",
        row.w
    );
}

#[test]
fn end_anchored_scroll_follows_growth() {
    let mut ui = Ui::headless().expect("headless ui");
    let input = input();
    let mut offsets = Vec::new();
    for rows in [20, 25, 30] {
        present(&mut ui, &input, |f| {
            f.scroll_area("log")
                .height(200.0)
                .anchor(ScrollAnchor::End)
                .show(|f| {
                    for i in 0..rows {
                        f.push_id_int(i);
                        f.column().height(30.0).empty();
                        f.pop_id();
                    }
                });
        });
        let mut y = 0.0;
        present(&mut ui, &input, |f| {
            f.scroll_area("log")
                .height(200.0)
                .anchor(ScrollAnchor::End)
                .show(|f| {
                    for i in 0..rows {
                        f.push_id_int(i);
                        f.column().height(30.0).empty();
                        f.pop_id();
                    }
                });
            y = f.scroll_offset("log").map_or(-1.0, |(_, y)| y);
        });
        offsets.push(y);
    }
    assert!(
        offsets[0] > 0.0 && offsets[1] > offsets[0] && offsets[2] > offsets[1],
        "{offsets:?}"
    );
}

#[test]
fn rich_text_lays_out_spans() {
    let mut ui = Ui::headless().expect("headless ui");
    let input = input();
    let mut plain = Rect::default();
    let mut rich = Rect::default();
    for _ in 0..2 {
        present(&mut ui, &input, |f| {
            plain = f.text("Run cargo test first").show().rect;
            rich = f
                .rich_text(&[
                    TextSpan::new("Run "),
                    TextSpan::new("cargo test")
                        .mono()
                        .background(Color::rgba(0, 0, 0, 32)),
                    TextSpan::new(" first").bold().italic(),
                ])
                .show()
                .rect;
        });
    }
    assert!(rich.w > 0.0 && rich.h > 0.0);
    assert!((rich.h - plain.h).abs() < 0.5, "one line either way");
    assert_eq!(ui.stats().duplicate_count, 0);
}

#[test]
fn rich_text_underline_span_preserves_spanned_layout() {
    let mut ui = Ui::headless().expect("headless ui");
    let input = input();
    let mut single_underline = Rect::default();
    let mut mixed_preedit = Rect::default();
    for _ in 0..2 {
        present(&mut ui, &input, |f| {
            f.row().show(|f| {
                single_underline = f
                    .rich_text(&[TextSpan::new("preedit").underline()])
                    .show()
                    .rect;
                mixed_preedit = f
                    .rich_text(&[
                        TextSpan::new("Note: "),
                        TextSpan::new("zhongwen").underline(),
                        TextSpan::new("|"),
                    ])
                    .show()
                    .rect;
            });
        });
    }
    assert!(single_underline.w > 0.0 && single_underline.h > 0.0);
    assert!(mixed_preedit.w > single_underline.w && mixed_preedit.h > 0.0);
    assert_eq!(ui.stats().duplicate_count, 0);
}

#[test]
fn popup_menu_builder_and_key_chars() {
    let mut ui = Ui::headless().expect("headless ui");
    let input = input();
    let items = [MenuItem::new("Open"), MenuItem::new("Close")];
    ui.frame(&input, |f| {
        f.place_open("m");
        let anchor = Rect {
            x: 10.0,
            y: 10.0,
            w: 40.0,
            h: 20.0,
        };
        assert_eq!(
            PopupMenu::new("m")
                .width(240.0)
                .item_height(32.0)
                .show(f, anchor, &items),
            None
        );
    });
    assert_eq!(key::char('K'), 'k' as i32);
    assert_eq!(key::char(','), ',' as i32);
}

#[test]
fn submenu_returns_full_slice_indices_and_respects_keep_open() {
    let mut ui = Ui::headless().expect("headless ui");
    let items = [
        MenuItem::new("Options").submenu(2..5),
        MenuItem::new("Quit"),
        MenuItem::new("Unavailable").disabled(true),
        MenuItem::new("Repeat").checked(true).keep_open(true),
        MenuItem::new("Finish"),
    ];
    let menu = PopupMenu::new("actions").root_count(2);
    ui.place_open("actions");
    for (key, expected, open) in [
        (key::DOWN, None, true),
        (key::RIGHT, None, true),
        (key::RETURN, Some(3), true),
        (key::RETURN, Some(3), true),
        (key::DOWN, None, true),
        (key::RETURN, Some(4), false),
    ] {
        let mut events = input();
        events.push_key(key, true, false);
        let chosen = present(&mut ui, &events, |f| menu.show(f, Rect::default(), &items));
        assert_eq!(chosen, expected);
        assert_eq!(ui.place_is_open("actions"), open);
    }
}
