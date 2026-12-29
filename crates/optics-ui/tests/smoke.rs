//! End-to-end smoke test: proves the whole chain works — bindgen generated the
//! bindings, the linker resolved liboptics_ui + liboptics_gfx, and a real headless
//! frame drives the widget set through the safe wrapper. No GPU required.

use optics_ui::{
    AnnouncementPriority, IconPath, Input, KeyConvention, TextBuf, Ui, VectorIcon, mods,
};

#[test]
fn register_vector_icon_accepts_valid_and_rejects_empty() {
    let mut ui = Ui::headless().expect("create headless ui");
    let info = VectorIcon::new()
        .stroke(
            IconPath::new()
                .circle(12.0, 12.0, 9.0)
                .move_to(12.0, 7.0)
                .line_to(12.0, 13.0),
        )
        .fill(IconPath::new().circle(12.0, 16.5, 1.2));
    let id = ui
        .register_icon(&info)
        .expect("valid vector icon registers");
    assert!(!id.is_none());
    assert!(ui.register_icon(&VectorIcon::new()).is_none());
    // Empty paths are dropped, so an icon of nothing but empty paths is empty.
    assert!(
        ui.register_icon(&VectorIcon::new().stroke(IconPath::new()))
            .is_none()
    );

    // Registration is also valid mid-frame, and the id draws in the same frame.
    let input = Input::new((200.0, 100.0), 1.0 / 60.0);
    let mut from_frame = None;
    ui.frame(&input, |f| {
        from_frame = f.register_icon(&info);
        if let Some(icon) = from_frame {
            f.icon(icon, 16.0);
        }
    });
    assert!(from_frame.is_some_and(|i| i != id));
    ui.unregister_icon(id);
}

#[test]
fn version_links_and_runs() {
    let v = optics_ui::version();
    assert!(!v.is_empty(), "version string should be non-empty");
    assert!(v.starts_with("0."), "unexpected version: {v}");
    assert!(!optics_ui::gfx::version().is_empty());
}

#[test]
fn frame_cursor_hints_round_trip_and_expire() {
    use optics_ui::CursorHint::*;
    let mut ui = Ui::headless().unwrap();
    let input = Input::new((320.0, 200.0), 1.0 / 60.0);
    for hint in [
        Busy, Crosshair, NotAllowed, ResizeNwse, ResizeNesw, Move, Copy, ZoomIn, ZoomOut, Hidden,
    ] {
        ui.frame(&input, |f| f.set_cursor_hint(hint));
        assert_eq!(ui.cursor_hint(), hint);
        ui.frame(&input, |_| {});
        assert_eq!(ui.cursor_hint(), Default);
    }
}

#[test]
fn control_cursor_policy_keeps_explicit_and_text_cursors() {
    use optics_ui::{CursorHint, CursorPolicy};
    let mut ui = Ui::headless().unwrap();
    let mut input = Input::new((320.0, 200.0), 1.0 / 60.0);
    input.set_cursor(10.0, 10.0);
    ui.frame(&input, |f| {
        f.set_control_cursor_policy(CursorPolicy::Arrow);
        f.checkbox("Confirm", &mut false);
    });
    assert_eq!(ui.cursor_hint(), CursorHint::Default);

    ui.frame(&input, |f| f.item("Disk").show());
    assert_eq!(ui.cursor_hint(), CursorHint::Default);
    ui.frame(&input, |f| f.item("Disk").pointer().show());
    assert_eq!(ui.cursor_hint(), CursorHint::Pointer);
    let mut name = TextBuf::new(32, "Name");
    ui.frame(&input, |f| f.textfield("Name", &mut name));
    assert_eq!(ui.cursor_hint(), CursorHint::Text);

    let mut other = Ui::headless().unwrap();
    other.frame(&input, |f| f.item("Disk").show());
    assert_eq!(other.cursor_hint(), CursorHint::Pointer);
}

#[test]
fn headless_frame_drives_widgets() {
    let mut ui = Ui::headless().expect("create headless ui");

    let mut wrap = true;
    let mut zoom = 1.5f32;
    let mut choice = 0i32;
    let mut name = TextBuf::new(64, "gfx");

    let input = Input::new((800.0, 600.0), 1.0 / 60.0);

    let clicked = ui.frame(&input, |f| {
        f.column().show_flat(|f| {
            f.label("Settings");
            f.label("A label");
            f.icon(optics_ui::Icon::ChevronRight, 16.0);
            f.separator();
            f.checkbox("Wrap", &mut wrap);
            f.switch("Compact mode", &mut wrap);
            f.row().items_center().show_flat(|f| {
                f.column().show_flat(|f| {
                    f.label("Tap to click");
                    f.label_with(
                        "Tap with one finger",
                        &optics_ui::LabelOpts {
                            size: 11.0,
                            ..Default::default()
                        },
                    );
                });
                f.flex(1.0);
                f.spacer(0.0);
                f.switch("tap-switch", &mut wrap);
            });
            f.slider("Zoom", &mut zoom, 0.5, 4.0);
            f.progress(0.4, 160.0, 8.0);
            f.badge("Beta", 0, true);
            f.radio("Option A", &mut choice, 0);
            f.radio("Option B", &mut choice, 1);
            f.textfield("Name", &mut name);
            f.button("Save")
        })
    });
    assert!(!clicked, "no input was supplied, nothing should click");
    assert_eq!(name.as_str(), "gfx");

    for _ in 0..3 {
        ui.frame(&input, |f| {
            f.button("Save");
            f.announce("Saved", AnnouncementPriority::Polite);
        });
    }
}

#[test]
fn patterns_combobox_and_toast_run_headless() {
    use optics_ui::patterns::{ComboBox, ComboBoxItem, ToastLevel, ToastQueue};

    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((800.0, 600.0), 1.0 / 60.0);
    let mut selected = -1i32;
    let items = [ComboBoxItem::new("Alpha"), ComboBoxItem::new("Beta")];
    let mut toasts = ToastQueue::new();
    toasts.push("Saved", ToastLevel::Success, 1.0);
    assert_eq!(toasts.len(), 1);

    let mut saw_open = false;
    let mut drawn = 0u32;
    for _ in 0..3 {
        ui.frame(&input, |f| {
            let r = ComboBox::new("cb").show(f, &items, &mut selected);
            saw_open |= r.open;
            drawn = toasts.show(f);
        });
    }
    assert!(!saw_open, "a combobox with no click must stay closed");
    assert_eq!(selected, -1);
    assert_eq!(drawn, 1, "the queued toast is drawn");
    assert!(!toasts.is_empty());
}

#[test]
fn patterns_nav_stack_runs_headless() {
    use optics_ui::patterns::{Nav, nav_back, nav_push};

    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((800.0, 600.0), 1.0 / 60.0);
    let mut route = 0u32;
    let mut changed = false;

    for _ in 0..2 {
        ui.frame(&input, |f| {
            let nav = Nav::new("nav", 3).show(f, &mut route, |f| {
                f.label("page");
            });
            changed |= nav.changed;
        });
    }
    assert_eq!(route, 0);
    assert!(!changed);

    ui.frame(&input, |f| {
        let _ = Nav::new("nav", 3).show(f, &mut route, |f| {
            assert!(nav_push(f, 2));
        });
    });
    assert_eq!(route, 2);

    ui.frame(&input, |f| {
        let nav = Nav::new("nav", 3).show(f, &mut route, |f| {
            assert!(nav_back(f));
        });
        assert!(nav.can_back || nav.can_forward);
        assert_eq!(nav.reachable(), &[0, 2], "2 is still one forward() away");
    });
    assert_eq!(route, 0);

    // Pushing after back() truncates the forward tail: route 2 is unreachable.
    ui.frame(&input, |f| {
        let nav = Nav::new("nav", 3).show(f, &mut route, |f| {
            assert!(nav_push(f, 1));
        });
        assert_eq!(nav.reachable(), &[0, 1]);
    });
    assert_eq!(route, 1);
}

#[test]
fn patterns_command_palette_runs_headless() {
    use optics_ui::patterns::{Palette, PaletteCommand};

    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((800.0, 600.0), 1.0 / 60.0);
    let commands = [
        PaletteCommand::new("Open File").hint("Ctrl+O"),
        PaletteCommand::new("Close Window").hint("Ctrl+W"),
    ];
    let mut open = true;
    let mut query = TextBuf::new(64, "");

    let mut visible = 0u32;
    let mut activated = 0i32;
    ui.frame(&input, |f| {
        let r = Palette::new("pal").show(f, &commands, &mut open, &mut query);
        visible = r.visible_count;
        activated = r.activated;
    });
    assert_eq!(visible, 2);
    assert_eq!(activated, -1);
    assert!(open, "no key was pressed, the palette stays open");

    open = false;
    ui.frame(&input, |f| {
        let r = Palette::new("pal").show(f, &commands, &mut open, &mut query);
        assert!(!r.open);
        assert_eq!(r.visible_count, 0);
    });
}

#[test]
fn headless_frame_drives_containers() {
    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((800.0, 600.0), 1.0 / 60.0);

    ui.frame(&input, |f| {
        f.column().show_flat(|f| {
            f.row().show_flat(|f| {
                f.selectable("General", true);
                f.selectable("Advanced", false);
                f.selectable("About", false);
            });

            f.scroll("list", |f| {
                f.column().show_flat(|f| {
                    for i in 0..10 {
                        f.label(&format!("item-{i}"));
                    }
                });
            });
        });
    });
}

#[test]
fn headless_frame_drives_grid_and_nested_flex() {
    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((800.0, 600.0), 1.0 / 60.0);

    ui.frame(&input, |f| {
        // Outer 1D Column
        f.column().gap(16.0).show_flat(|f| {
            f.label("Dashboard");

            // 2D Grid with 3 columns, Bento layout
            f.grid(3)
                .col_gap(10.0)
                .row_gap(10.0)
                .padding(12.0)
                .show(|f| {
                    // Card 1: 2 cols x 1 row with nested 1D Row
                    f.column().col_span(2).row_span(1).show_flat(|f| {
                        f.label("Hero Card (2x1)");
                        f.row().show_flat(|f| {
                            f.button("Action A");
                            f.button("Action B");
                        });
                    });

                    // Card 2: 1 col x 2 rows
                    f.column().col_span(1).row_span(2).show_flat(|f| {
                        f.label("Tall Card (1x2)");
                    });

                    // Card 3: 1 col x 1 row
                    f.column().col_span(1).row_span(1).show_flat(|f| {
                        f.label("Tile 1");
                    });

                    // Card 4: 1 col x 1 row
                    f.column().col_span(1).row_span(1).show_flat(|f| {
                        f.label("Tile 2");
                    });
                });
        });
    });
}

#[test]
fn headless_theme_round_trip() {
    let mut ui = Ui::headless().unwrap();
    let input = Input::default();
    let dark = optics_ui::Theme::dark();
    assert_eq!(ui.frame(&input, |f| f.theme().bg()), dark.bg());
    ui.set_theme(optics_ui::Theme::from_raw(Default::default()));
    assert_eq!(
        ui.frame(&input, |f| f.theme().bg()),
        optics_ui::Color::TRANSPARENT
    );
}

#[test]
fn theme_minimalist_defaults() {
    let def = optics_ui::Theme::default();
    let dark = optics_ui::Theme::dark();

    assert_eq!(def.border_width(), 0.0);
    assert_eq!(dark.border_width(), 0.0);

    // Semantic surface tokens
    assert_ne!(def.surface().raw(), 0);
    assert_ne!(def.surface_sunken().raw(), 0);
    assert_ne!(def.surface_elevated().raw(), 0);
    assert_ne!(dark.surface().raw(), 0);
    assert_ne!(dark.surface_sunken().raw(), 0);
    assert_ne!(dark.surface_elevated().raw(), 0);
}

#[test]
fn headless_frame_drives_wrap_and_stack_containers() {
    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((800.0, 600.0), 1.0 / 60.0);

    ui.frame(&input, |f| {
        // Flow wrap layout
        f.wrap().gap(8.0).row_gap(10.0).show_flat(|f| {
            f.button("Tag 1");
            f.button("Tag 2");
            f.button("Tag 3");
        });

        // Layering stack layout
        f.stack().padding(4.0).show(|f| {
            f.label("Base Background");
            f.button("Overlay Action");
        });
    });
}

#[test]
fn patterns_datagrid_tree_and_menu() {
    let mut ui = optics_ui::Ui::headless().unwrap();
    let input = optics_ui::Input::default();

    let mut cols = vec![
        optics_ui::patterns::DataGridCol::new("ID").width(60.0),
        optics_ui::patterns::DataGridCol::new("Name").width(120.0),
    ];
    let cells = ["1", "Item A", "2", "Item B"];
    let mut selected_row = 0;

    let mut tree_items = vec![
        optics_ui::patterns::TreeItem::new("Root")
            .id(1)
            .expanded(true),
        optics_ui::patterns::TreeItem::new("Child 1")
            .id(2)
            .depth(1)
            .leaf(true),
        optics_ui::patterns::TreeItem::new("Child 2")
            .id(3)
            .depth(1)
            .leaf(true),
    ];

    let menubar_items = vec![
        optics_ui::patterns::MenubarItem::new("File", "file_menu"),
        optics_ui::patterns::MenubarItem::new("Help", "help_menu"),
    ];

    ui.frame(&input, |f| {
        // DataGrid
        optics_ui::patterns::DataGrid::new("test_grid").show(
            f,
            &mut cols,
            &cells,
            2,
            &mut selected_row,
        );

        // TreeView
        optics_ui::patterns::TreeView::new("test_tree").show(f, &mut tree_items);

        // Menubar
        let (_open_menu, anchor) = optics_ui::patterns::menubar(f, "test_mb", &menubar_items);

        if let Some(anchor_rect) = anchor {
            let menu_items = vec![
                optics_ui::patterns::MenuItem::new("New"),
                optics_ui::patterns::MenuItem::separator(),
                optics_ui::patterns::MenuItem::new("Exit"),
            ];
            optics_ui::patterns::PopupMenu::new("file_menu").show(f, anchor_rect, &menu_items);
        }
    });
}

/// A failed ui call must carry gfx's own diagnostic, not just the result code.
///
/// `OPTICS_GFX_ERROR_INVALID_ARGUMENT` alone cannot distinguish a degenerate rect from
/// an out-of-bounds one from a double-begun pass, and each needs a different fix.
/// gfx records *which entry point* rejected the call and *why* in a
/// thread-local slot that the next failing call overwrites — so the only moment
/// the detail can be captured is at the failure site, inside the wrapper. This
/// test exists because losing it is otherwise a silent regression: the error
/// still reports a plausible code, and nothing complains.
#[test]
fn a_failed_call_carries_the_gfx_diagnostic() {
    // A null ui is rejected by `optics_ui_snapshot_activate`, and the rejection goes
    // through `Error::from_result`, which is the seam under test.
    let rc = unsafe {
        optics_ui::sys::optics_ui_snapshot_activate(std::ptr::null_mut(), std::ptr::null_mut())
    };
    assert_ne!(
        rc,
        optics_ui::sys::optics_gfx_result::OPTICS_GFX_OK,
        "null arguments must be rejected"
    );

    let diagnostic = optics_ui::GfxDiagnostic::for_test(rc);
    let rendered = diagnostic.to_string();
    assert!(
        rendered.contains("OPTICS_GFX_ERROR"),
        "the diagnostic must name the gfx code, not print a bare integer: {rendered}"
    );
    assert_ne!(diagnostic.code, 0, "the discriminant must survive");
    assert_eq!(
        diagnostic.code_name,
        format!("{rc:?}"),
        "code_name must be the C enum's own name so logs stay greppable"
    );

    /* The cause, not just the class. `OPTICS_GFX_ERROR_INVALID_ARGUMENT` alone cannot
     * distinguish a null handle from a degenerate rect from an out-of-bounds
     * scope; the message is what names which. Requiring it here is what stops a
     * future refactor from quietly reverting to a code-only error — the shape
     * would still compile and every "did it fail" test would still pass. */
    assert!(
        rendered.contains("optics_ui_snapshot_activate"),
        "the diagnostic must name the entry point that rejected the call: {rendered}"
    );
    assert!(
        diagnostic.message.is_some(),
        "the diagnostic must carry the human-readable cause: {rendered}"
    );
    assert!(
        diagnostic.line > 0,
        "the diagnostic must point at the rejecting site: {rendered}"
    );
}

#[test]
fn frame_focus_targets_only_the_field_in_the_current_scope() {
    let mut ui = Ui::headless().unwrap();
    let mut fields = [TextBuf::new(32, ""), TextBuf::new(32, "")];
    for (frame, text) in ["a", "b"].into_iter().enumerate() {
        let mut input = Input::new((400., 200.), 1. / 60.);
        input.set_text(text);
        ui.frame(&input, |f| {
            f.column().show(|f| {
                for (index, buf) in fields.iter_mut().enumerate() {
                    f.push_id_int(index as i64);
                    if frame == 0 && index == 1 {
                        assert!(f.focus("search"));
                        assert!(!f.focus(""));
                    }
                    f.textfield("search", buf);
                    assert_eq!(f.response().focused, index == 1);
                    f.pop_id();
                }
            });
        });
    }
    assert_eq!(fields[0].as_str(), "");
    assert_eq!(fields[1].as_str(), "ab");
}

/// The caret blink is a *phase*, and the host's two questions about it are not
/// interchangeable (ADR-0151).
///
/// Pinned here because the binding is where a host reads them, and the failure
/// they exist to prevent is a silent one: reporting "a caret exists" as damage
/// makes `optics_ui_frame_needs_repaint` permanently true, so a host with a focused
/// text field can never reach quiescence and composites the whole output at the
/// panel rate for a caret that changes twice a second.
#[test]
fn caret_blink_is_a_phase_with_a_separate_clock() {
    let mut ui = Ui::headless().expect("create headless ui");

    // No text widget has claimed the caret, so neither question has anything to
    // report — a focused-field contract must not fabricate a clock.
    let mut name = TextBuf::new(64, "hello");
    let input = Input::new((800.0, 600.0), 0.0);
    ui.frame(&input, |f| {
        f.textfield("caret-field", &mut name);
    });
    assert!(
        !ui.caret_clock_live(),
        "an unfocused field runs no blink clock"
    );
    assert!(!ui.caret_flip_pending(), "an unfocused field cannot flip");
    assert!(ui.caret_visible(), "with no blink the caret is solid");

    // Focus it through the safe surface, exactly as a host would.
    assert!(ui.focus("caret-field"), "the field must be focusable");
    ui.frame(&input, |f| {
        f.textfield("caret-field", &mut name);
    });
    assert!(
        ui.caret_clock_live(),
        "a focused text field must run a blink clock"
    );

    /* The clock is a *level* and the flip is an *edge*, so advancing within one
     * half-cycle must keep the clock live while owing no paint. Both facts are
     * asserted together on purpose: a test that only checked "no flip" would
     * pass for a caret that never blinks at all. */
    let step = Input::new((800.0, 600.0), 0.05);
    let mut flips = 0;
    for _ in 0..40 {
        ui.frame(&step, |f| {
            f.textfield("caret-field", &mut name);
        });
        assert!(ui.caret_clock_live(), "the clock must stay live");
        if ui.caret_flip_pending() {
            flips += 1;
            /* Presenting is what consumes a flip: the presented phase is
             * recorded on activation, never on build, so a skipped frame keeps
             * its flip pending instead of dropping it. */
            let snapshot = ui.snapshot().expect("snapshot");
            ui.activate(&snapshot).expect("activate");
            assert!(
                !ui.caret_flip_pending(),
                "activating must consume the flip it presented"
            );
        }
    }
    /* 40 frames at 50 ms is 2 s, i.e. under two 1.06 s periods, so a correct
     * contract owes roughly two to four paints — never 40 and never zero. */
    assert!(
        (1..=8).contains(&flips),
        "a 1.06 s blink owes a few paints over 2 s, got {flips}"
    );
}

/// Disabling the blink makes the caret solid *and* silent, and re-enabling names
/// a period rather than assuming the library default (ADR-0151).
#[test]
fn a_disabled_blink_is_solid_and_reports_nothing() {
    let mut ui = Ui::headless().expect("create headless ui");
    ui.set_caret_blink(0.0);

    let mut name = TextBuf::new(64, "hello");
    let input = Input::new((800.0, 600.0), 1.0 / 60.0);
    ui.frame(&input, |f| {
        f.textfield("solid-caret", &mut name);
    });
    assert!(ui.focus("solid-caret"), "the field must be focusable");
    ui.frame(&input, |f| {
        f.textfield("solid-caret", &mut name);
    });

    assert!(
        !ui.caret_clock_live(),
        "a disabled blink runs no clock, so nothing keeps a host awake"
    );
    assert!(!ui.caret_flip_pending(), "a solid caret never flips");
    assert!(
        ui.caret_visible(),
        "a disabled blink leaves the caret painted"
    );

    // Leaving reduced motion has to restore the blink. There is no "reset to
    // default" entry point — `period <= 0` *is* off — so the constant exists,
    // and this asserts it is a usable period rather than a placeholder.
    const { assert!(optics_ui::DEFAULT_CARET_BLINK_PERIOD_S > 0.0) };
    ui.set_caret_blink(optics_ui::DEFAULT_CARET_BLINK_PERIOD_S);
    ui.frame(&input, |f| {
        f.textfield("solid-caret", &mut name);
    });
    assert!(
        ui.caret_clock_live(),
        "restoring the default period must bring the clock back"
    );
}

#[test]
fn unified_corner_radii_across_gfx_and_ui_builders() {
    // optics_ui::CornerRadii is re-exported directly from optics_gfx (one type).
    let tab: optics_gfx::CornerRadii = optics_ui::CornerRadii::bottom(8.0);
    assert_eq!(tab, optics_ui::CornerRadii::new(0.0, 0.0, 8.0, 8.0));
    assert_eq!(tab.max_radius(), 8.0);

    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((320.0, 200.0), 1.0 / 60.0);
    let bg = optics_ui::Color::rgba(40, 80, 160, 255);
    ui.frame(&input, |f| {
        f.column()
            .bg(bg)
            .corner_radii(tab)
            .corner_curvature(0.6)
            .show_flat(|f| {
                f.row()
                    .bg(bg)
                    .corner_radii(12.0)
                    .corner_curvature(1.0)
                    .show_flat(|f| f.label("uniform via Into<CornerRadii>"));
                f.stack()
                    .bg(bg)
                    .corner_radii([0.0, 0.0, 16.0, 0.0])
                    .corner_curvature(0.5)
                    .show(|f| f.label("quarter-arc"));
                f.grid(2)
                    .bg(bg)
                    .corner_radii(optics_ui::CornerRadii::top(10.0))
                    .corner_curvature(0.7)
                    .show(|f| {
                        f.label("a");
                        f.label("b");
                    });
            });
    });
}

#[test]
fn motion_primitives_integrate_with_ui_reduced_motion() {
    use optics_ui::motion::{Hysteresis, Spring, SpringParams};

    let mut ui = Ui::headless().expect("create headless ui");
    assert!(!ui.reduced_motion());

    let mut spring = Spring::new(0.0);
    let mut badge = Hysteresis::new(false);
    let params = SpringParams::snappy();

    let mid = spring.advance(1.0, params, 1.0 / 60.0, ui.reduced_motion());
    assert!(mid > 0.0 && mid < 1.0);
    assert!(!badge.step(true, 0.0, 0.0, 0.0, 0.5, 1.0 / 60.0, ui.reduced_motion()));

    ui.set_reduced_motion(true);
    assert_eq!(
        spring.advance(1.0, params, 1.0 / 60.0, ui.reduced_motion()),
        1.0
    );
    assert!(badge.step(true, 0.0, 0.0, 0.0, 0.5, 1.0 / 60.0, ui.reduced_motion()));
}

/// ADR-0181: the display list handed to a viewport is only borrowed for the
/// `show()` call. Dropping it inside the build closure — before the frame ends
/// and before the snapshot compiles it — must be sound, because ui keeps its
/// own reference for the lifetime of the frame's commands.
#[test]
fn viewport_display_list_may_drop_inside_the_frame() {
    use optics_ui::gfx::Encoder;

    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((320.0, 200.0), 1.0 / 60.0);
    for revision in 1..=3u64 {
        ui.frame(&input, |f| {
            let mut enc = Encoder::new().expect("encoder");
            enc.fill_rect(0.0, 0.0, 64.0, 32.0, 0xff30_80f0);
            let list = enc.finish().expect("display list");
            let response = f
                .viewport("canvas", Some(&list), revision)
                .size(120.0, 80.0)
                .show();
            assert!(!response.clicked);
            drop(list); // the caller's reference ends here, mid-frame
        });
        let snapshot = ui.snapshot().expect("snapshot compiles the dropped list");
        ui.activate(&snapshot).expect("activate");
    }
}

#[test]
fn key_convention_is_the_platforms_own() {
    let ui = Ui::headless().expect("create headless ui");
    let want = if cfg!(target_vendor = "apple") {
        KeyConvention::Mac
    } else {
        KeyConvention::Pc
    };
    assert_eq!(ui.key_convention(), want);
    assert_eq!(KeyConvention::Mac.shortcut_mod(), mods::SUPER);
    assert_eq!(KeyConvention::Pc.shortcut_mod(), mods::CTRL);
}

#[test]
fn dropdown_anchors_popup_below_trigger_not_origin() {
    use optics_ui::{Insets, MouseButton, PlaceOpts, Rect};

    let mut ui = Ui::headless().expect("create headless ui");
    let items = ["Alpha", "Beta", "Gamma"];
    let mut selected = 0;

    let run = |ui: &mut Ui, input: &Input, selected: &mut i32, open_now: bool| -> (bool, Rect) {
        let mut changed = false;
        let mut trigger_rect = Rect::default();
        ui.frame(input, |f| {
            f.column()
                .width(640.0)
                .height(480.0)
                .padding(Insets::all(0.0))
                .gap(0.0)
                .show(|f| {
                    f.spacer(100.0);
                    f.row().width(640.0).gap(0.0).show(|f| {
                        f.spacer(200.0);
                        let probe = f.button_response("probe_anchor");
                        trigger_rect = probe.rect;
                        if open_now {
                            f.place_open("test_dd_dropdown_menu");
                        }
                        changed = f.dropdown("test_dd", selected, &items);
                    });
                });
        });
        let snap = ui.snapshot().expect("snapshot");
        ui.activate(&snap).expect("activate");
        (changed, trigger_rect)
    };

    let idle = Input::new((640.0, 480.0), 1.0 / 60.0);
    // Frame 1: lay out trigger at (200, 100).
    let _ = run(&mut ui, &idle, &mut selected, false);
    // Frame 2: open dropdown and read trigger's resolved screen rect.
    let (_, trigger_rect) = run(&mut ui, &idle, &mut selected, true);
    assert!(
        trigger_rect.x >= 199.0 && trigger_rect.y >= 99.0 && trigger_rect.h > 0.0,
        "expected trigger at (200, 100), got {trigger_rect:?}"
    );

    // Frame 3 + 4: click the second item ("Beta") directly below `test_dd`
    // (which sits immediately to the right of `probe_anchor`).
    // If the popup had mistakenly anchored at (0, 0), this click would miss.
    let click_x = trigger_rect.x + trigger_rect.w + 16.0;
    let click_y = trigger_rect.y + trigger_rect.h + 44.0;
    let mut press = Input::new((640.0, 480.0), 1.0 / 60.0);
    press
        .set_cursor(click_x, click_y)
        .set_mouse_down(MouseButton::Left, true)
        .set_mouse_pressed(MouseButton::Left, true);
    let _ = run(&mut ui, &press, &mut selected, false);

    let mut release = Input::new((640.0, 480.0), 1.0 / 60.0);
    release
        .set_cursor(click_x, click_y)
        .set_mouse_released(MouseButton::Left, true);
    let (changed, _) = run(&mut ui, &release, &mut selected, false);

    assert!(
        changed && selected == 1,
        "expected clicking ({click_x}, {click_y}) inside anchored popup to select Beta (1), got changed={changed}, selected={selected}"
    );

    let anchored = PlaceOpts::anchored(Rect {
        x: 200.0,
        y: 100.0,
        w: 80.0,
        h: 32.0,
    });
    assert_eq!(anchored.rect.x, 200.0);
    assert_eq!(anchored.rect.y, 100.0);
    assert!(anchored.transient && anchored.interactive);
    assert!(!anchored.unclamped);
}

#[test]
fn unclamped_place_translates_across_viewport_edges() {
    use optics_ui::{Band, PlaceMode, PlaceOpts, Rect};

    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((400.0, 300.0), 1.0 / 60.0);
    let mut sheet_bounds = None;

    for _ in 0..2 {
        ui.frame(&input, |f| {
            sheet_bounds = f.node_bounds("sheet");
            f.clip_begin(Rect {
                x: 0.0,
                y: 0.0,
                w: 400.0,
                h: 300.0,
            });
            f.place(
                "sheet",
                &PlaceOpts {
                    band: Band::Chrome,
                    mode: PlaceMode::Exact,
                    rect: Rect {
                        x: 0.0,
                        y: 180.0,
                        w: 400.0,
                        h: 300.0,
                    },
                    interactive: true,
                    unclamped: true,
                    ..PlaceOpts::default()
                },
                |_| {},
            );
            f.clip_end();
        });
    }

    let bounds = sheet_bounds.expect("sheet bounds should be recorded");
    assert!(
        (bounds.y - 180.0).abs() < 0.01,
        "expected y=180, got {bounds:?}"
    );
    assert!(
        (bounds.h - 300.0).abs() < 0.01,
        "expected h=300, got {bounds:?}"
    );
}

#[test]
fn stack_default_wraps_overlay_child_instead_of_stretching() {
    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((320.0, 200.0), 1.0 / 60.0);
    let mut overlay_rect = optics_ui::Rect::default();

    for _ in 0..2 {
        ui.frame(&input, |f| {
            f.stack().width(300.0).height(180.0).show(|f| {
                f.column().width(300.0).height(180.0).show(|_| {});
                let (resp, ()) = f.row().id("hud-pill").padding_xy(8.0, 4.0).show(|f| {
                    f.spacer(80.0);
                });
                overlay_rect = resp.rect;
            });
        });
        let snap = ui.snapshot().expect("snapshot");
        ui.activate(&snap).expect("activate");
    }

    assert!(
        overlay_rect.w > 90.0 && overlay_rect.w < 140.0,
        "stack overlay should wrap its content (~96px), not stretch to 300px: {overlay_rect:?}"
    );
}

#[test]
fn viewport_corner_radii_clips_display_list_corners() {
    use optics_ui::gfx::{Canvas, CanvasPassOptions, Encoder};

    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((64.0, 64.0), 1.0 / 60.0);

    ui.frame(&input, |f| {
        let mut enc = Encoder::new().expect("encoder");
        enc.fill_rect(0.0, 0.0, 64.0, 64.0, 0xffff_2020);
        let list = enc.finish().expect("display list");
        f.viewport("rounded-vp", Some(&list), 1)
            .size(64.0, 64.0)
            .corner_radii(18.0)
            .show();
    });
    let snap = ui.snapshot().expect("snapshot");
    ui.activate(&snap).expect("activate");

    let mut canvas = Canvas::new_cpu(64, 64, 1.0).expect("cpu canvas");
    let session = canvas
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(0xff00_0000),
                ..Default::default()
            },
        )
        .expect("begin cpu session");
    // SAFETY: session is open on a live CPU canvas.
    unsafe { snap.submit(session.as_raw() as *mut _) }.expect("submit snapshot");
    session.end().expect("end cpu session");

    let (_, _, stride, px) = canvas.read_pixels().expect("read pixels");
    let stride = stride as usize;
    let pixel = |x: usize, y: usize| -> [u8; 4] {
        let off = y * stride + x * 4;
        [px[off], px[off + 1], px[off + 2], px[off + 3]]
    };

    let corner = pixel(1, 1);
    let center = pixel(32, 32);
    assert!(
        corner[0] < 16 && corner[1] < 16 && corner[2] < 16,
        "top-left corner (1,1) should be clipped to black background, got {corner:?}"
    );
    assert!(
        center[0] > 220 && center[1] < 60 && center[2] < 60,
        "center (32,32) should show red display list content, got {center:?}"
    );
}

#[test]
fn dialog_pattern_renders_scrim_and_centered_surface_cleanly() {
    use optics_ui::patterns::{Dialog, DialogSize};
    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((960.0, 640.0), 1.0 / 60.0);
    let mut body_ran = false;
    let out = ui.frame(&input, |f| {
        Dialog::new("smoke_dialog", "Smoke Dialog")
            .size(DialogSize::NORMAL)
            .show(f, (960.0, 640.0), |f| {
                body_ran = true;
                if f.button("Action") {
                    return 7u32;
                }
                0
            })
    });
    assert!(body_ran);
    assert!(out.is_some());
    let stats = ui.stats();
    assert!(stats.overflow.is_empty(), "overflow: {:?}", stats.overflow);
    assert_eq!(stats.duplicate_count, 0);
}

#[test]
fn widget_tooltip_requests_builds_only_until_reveal() {
    let mut ui = Ui::headless().unwrap();
    ui.set_reduced_motion(true);
    let mut input = Input::new((400., 300.), 0.25);
    input.set_cursor(20., 12.);
    for pending in [false, true, true, false, false] {
        ui.frame(&input, |f| {
            f.action("Save")
                .tooltip("Save changes")
                .size(100., 40.)
                .show();
        });
        assert_eq!(ui.anim_pending(), pending);
        let snap = ui.snapshot().unwrap();
        ui.activate(&snap).unwrap();
    }
}

#[test]
fn tooltip_place_opts_flip_above_and_clamp_in_viewport() {
    use optics_ui::{Align, Band, LayoutOpts, PlaceMode, PlaceOpts, Rect};

    let anchor = Rect {
        x: 370.0,
        y: 272.0,
        w: 24.0,
        h: 24.0,
    };
    let opts = PlaceOpts::tooltip(anchor);
    assert_eq!(opts.band, Band::Tooltip);
    assert_eq!(opts.mode, PlaceMode::Tooltip);
    assert_eq!(opts.anchor_align, Align::Center);
    assert!(!opts.transient);
    assert!(!opts.interactive);

    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((400.0, 300.0), 1.0 / 60.0);
    let mut tip_bounds = None;

    for _ in 0..2 {
        ui.frame(&input, |f| {
            tip_bounds = f.node_bounds("custom-tip");
            let mut po = PlaceOpts::tooltip(anchor);
            po.layout = LayoutOpts {
                width: 120.0,
                height: 26.0,
                ..LayoutOpts::default()
            };
            f.place("custom-tip", &po, |_| {});
        });
        let snap = ui.snapshot().expect("snapshot");
        ui.activate(&snap).expect("activate");
    }

    let bounds = tip_bounds.expect("tooltip bounds should be recorded");
    assert!(
        bounds.y + bounds.h <= anchor.y - 5.9,
        "tooltip should flip above bottom-edge anchor: {bounds:?}"
    );
    assert!(
        bounds.x + bounds.w <= 394.1,
        "tooltip should clamp inside right viewport margin: {bounds:?}"
    );
}

#[test]
fn damage_rects_empty_slice_returns_true_count() {
    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((400.0, 300.0), 1.0 / 60.0);

    ui.frame(&input, |f| {
        f.label("Hello");
    });
    let count = ui.damage_rects(&mut []);
    assert!(
        count > 0,
        "empty slice must return the resolved damage count"
    );
    let mut rects = vec![optics_ui::Rect::default(); count];
    assert_eq!(ui.damage_rects(&mut rects), count);
}

#[test]
fn datagrid_empty_cell_texts_is_safe_and_short_slice_panics() {
    use optics_ui::patterns::{DataGrid, DataGridCol};

    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((400.0, 300.0), 1.0 / 60.0);
    let mut cols = [
        DataGridCol::new("Name").width(120.0),
        DataGridCol::new("Size").width(80.0),
    ];
    let mut sel = 0usize;

    // Empty cell_texts passes null to C (safe).
    ui.frame(&input, |f| {
        let _ = DataGrid::new("grid_empty").show(f, &mut cols, &[], 3, &mut sel);
    });

    // Non-empty cell_texts shorter than row_count * cols.len() must panic instead of OOB reading.
    let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        ui.frame(&input, |f| {
            let _ = DataGrid::new("grid_short").show(f, &mut cols, &["only_one"], 2, &mut sel);
        });
    }));
    assert!(result.is_err());
}

#[test]
fn input_set_text_truncates_on_utf8_boundary() {
    let mut input = Input::default();
    let long = "中".repeat(100); // 300 bytes > 255 byte buffer
    input.set_text(&long);
    assert!(input.text().len() <= 255);
    assert_eq!(input.text().len() % 3, 0);
}

#[test]
fn style_merge_preserves_unset_fields_and_overrides_set_fields() {
    use optics_ui::{Color, Style};

    let red = Color::rgb(220, 20, 20);
    let blue = Color::rgb(20, 60, 220);
    let base = Style::new()
        .with_fg(red)
        .with_corner_radius(8.0)
        .with_padding(12.0);
    let over = Style::new().with_bg(blue).with_padding(4.0);
    let merged = base.merge(over).raw();

    assert_eq!(merged.fg, red.raw());
    assert_eq!(merged.bg, blue.raw());
    assert_eq!(merged.corner_radius, 8.0);
    assert_eq!(merged.padding, 4.0);
}

#[test]
fn builders_compose_style_skip_tab_and_label_line_gap() {
    use optics_ui::{Color, LabelOpts, Style, key};

    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((320.0, 200.0), 1.0 / 60.0);
    let mut first_id = 0u64;
    let mut skipped_id = 0u64;
    let mut third_id = 0u64;
    let mut tight_h = 0.0f32;
    let mut loose_h = 0.0f32;

    // Frame 1: seed widgets and activate snapshot so frame 2 sees solved rects.
    ui.frame(&input, |f| {
        f.column().show(|f| {
            first_id = f.action("First").show().id;
            skipped_id = f
                .action("Skipped")
                .skip_tab(true)
                .style(Style::new().with_bg(Color::rgb(10, 20, 30)))
                .style(Style::new().with_corner_radius(6.0))
                .show()
                .id;
            third_id = f.action("Third").show().id;

            f.label_with(
                "Line one wraps onto a second line cleanly",
                &LabelOpts {
                    wrap: true,
                    max_width: 90.0,
                    ..Default::default()
                },
            );
            f.label_with(
                "Line one wraps onto a second line cleanly",
                &LabelOpts {
                    wrap: true,
                    max_width: 90.0,
                    line_gap: 14.0,
                    ..Default::default()
                },
            );
        });
    });
    let snap = ui.snapshot().expect("snapshot");
    ui.activate(&snap).expect("activate");

    // Frame 2: layout rects from frame 1 are now populated.
    ui.frame(&input, |f| {
        f.column().show(|f| {
            let _ = f.action("First").show();
            let _ = f.action("Skipped").skip_tab(true).show();
            let _ = f.action("Third").show();
            f.label_with(
                "Line one wraps onto a second line cleanly",
                &LabelOpts {
                    wrap: true,
                    max_width: 90.0,
                    ..Default::default()
                },
            );
            tight_h = f.response().rect.h;
            f.label_with(
                "Line one wraps onto a second line cleanly",
                &LabelOpts {
                    wrap: true,
                    max_width: 90.0,
                    line_gap: 14.0,
                    ..Default::default()
                },
            );
            loose_h = f.response().rect.h;
        });
    });
    assert!(
        loose_h > tight_h + 10.0,
        "line_gap should increase wrapped label height: loose={loose_h}, tight={tight_h}"
    );

    // Tab twice: First -> Third (skipping "Skipped"). Tab focus advances at
    // optics_ui_end, so stats().focused_id reflects the newly focused node.
    for step in 0..2 {
        let mut tab_in = Input::new((320.0, 200.0), 1.0 / 60.0);
        tab_in.push_key(key::TAB, true, false);
        ui.frame(&tab_in, |f| {
            f.column().show(|f| {
                let _ = f.action("First").show();
                let _ = f.action("Skipped").skip_tab(true).show();
                let _ = f.action("Third").show();
            });
        });
        let focused = ui.stats().focused_id;
        assert_ne!(
            focused, skipped_id,
            "skip_tab button must not take Tab focus"
        );
        if step == 0 {
            assert_eq!(focused, first_id);
        } else {
            assert_eq!(focused, third_id, "Tab should advance directly to Third");
        }
    }
}
