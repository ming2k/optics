use super::*;

#[test]
fn approach_snaps_on_first_frame_eases_and_respects_reduced_motion() {
    let mut ui = Ui::headless().expect("headless ui");
    let input = Input::new((320.0, 200.0), 1.0 / 60.0);

    // First observation snaps directly to target without pending animation.
    let mut first = 0.0;
    ui.frame(&input, |frame| {
        first = frame.approach("##lift", 1.0, 12.0);
    });
    assert!((first - 1.0).abs() < 1e-5);
    assert!(!ui.anim_pending());

    // Changing target eases smoothly and marks anim_pending until settled.
    let mut prev = first;
    let mut settled = false;
    for _ in 0..90 {
        let mut cur = 0.0;
        ui.frame(&input, |frame| {
            cur = frame.approach("##lift", 0.0, 12.0);
        });
        assert!(cur <= prev && cur >= 0.0);
        prev = cur;
        if !ui.anim_pending() {
            settled = true;
            break;
        }
    }
    assert!(settled);
    assert!(prev.abs() < 1e-4);

    // Reduced motion resolves in a single frame with anim_pending == false.
    ui.set_reduced_motion(true);
    let mut snapped = 0.0;
    ui.frame(&input, |frame| {
        assert!(frame.reduced_motion());
        snapped = frame.approach("##lift", 1.0, 12.0);
    });
    assert!((snapped - 1.0).abs() < 1e-5);
    assert!(!ui.anim_pending());
}

#[test]
fn node_motion_tracks_hover_and_active_even_with_transparent_hover_bg() {
    let mut ui = Ui::headless().expect("headless ui");
    let mut input = Input::new((320.0, 200.0), 1.0 / 60.0);

    let build = |frame: &mut Frame<'_>| -> (NodeMotion, Response) {
        let mut pre = NodeMotion::default();
        let mut resp = Response::default();
        frame.column().width(320.0).height(200.0).show(|frame| {
            pre = frame.motion("##custom-btn");
            let (r, ()) = frame
                .row()
                .id_label("##custom-btn", "Play")
                .width(60.0)
                .height(40.0)
                .bg(Color::TRANSPARENT)
                .show(|frame| {
                    frame.label("Play");
                });
            resp = r;
        });
        (pre, resp)
    };

    let run_frame = |ui: &mut Ui, input: &Input| -> (NodeMotion, Response) {
        let out = ui.frame(input, build);
        let snap = ui.snapshot().expect("snapshot");
        ui.activate(&snap).expect("activate");
        out
    };

    // Frame 1: lay out a frameless pressable row.
    let (first_motion, _) = run_frame(&mut ui, &input);
    assert_eq!(first_motion, NodeMotion::default());

    // Frame 2: read arranged rect from response and hover its center on Frame 3.
    let (_, r2) = run_frame(&mut ui, &input);
    let rect = r2.rect;
    assert!(rect.w > 0.0 && rect.h > 0.0, "arranged rect={rect:?}");

    // Frame 3: hover inside rect and verify eased hover_t > 0.
    input.set_cursor(rect.x + rect.w * 0.5, rect.y + rect.h * 0.5);
    let (_, r3) = run_frame(&mut ui, &input);
    assert!(r3.hovered, "expected hovered inside {rect:?}");
    assert!(
        r3.hover_t > 0.0 && r3.hover_t < 1.0,
        "expected eased hover_t in (0,1), got {}",
        r3.hover_t
    );
    assert!(ui.anim_pending());

    // Frame 4: reading frame.motion("##custom-btn") before building returns the eased value.
    let (pre_motion, _) = run_frame(&mut ui, &input);
    assert!(pre_motion.hover_t > 0.0);
}

#[test]
fn memo_skips_clean_subtree_and_rebuilds_on_version_change() {
    let mut ui = Ui::headless().expect("headless ui");
    let mut input = Input::new((640.0, 480.0), 1.0 / 60.0);
    input.set_cursor(600.0, 450.0);

    let mut runs = 0u32;
    let rebuilt1 = ui.frame(&input, |f| {
        f.memo("sidebar", 1, |f| {
            runs += 1;
            f.label("Static");
            let _ = f.button("Click");
        })
    });
    assert!(rebuilt1);
    assert_eq!(runs, 1);

    let rebuilt2 = ui.frame(&input, |f| {
        f.memo("sidebar", 1, |f| {
            runs += 1;
            f.label("Static");
            let _ = f.button("Click");
        })
    });
    assert!(!rebuilt2);
    assert_eq!(runs, 1);

    let rebuilt3 = ui.frame(&input, |f| {
        f.memo("sidebar", 2, |f| {
            runs += 1;
            f.label("Updated");
            let _ = f.button("Click");
        })
    });
    assert!(rebuilt3);
    assert_eq!(runs, 2);
}

#[test]
fn memo_refreshes_hover_hints_when_control_policy_changes() {
    let mut ui = Ui::headless().unwrap();
    let mut input = Input::new((320.0, 200.0), 1.0 / 60.0);
    input.set_cursor(-1.0, -1.0);
    let mut build = |policy| {
        ui.frame(&input, |f| {
            f.set_control_cursor_policy(policy);
            f.memo("actions", 1, |f| {
                f.button("Save");
            })
        })
    };
    assert!(build(CursorPolicy::Auto));
    assert!(!build(CursorPolicy::Auto));
    assert!(build(CursorPolicy::Arrow));
    assert!(!build(CursorPolicy::Arrow));
}

#[test]
fn for_each_and_caller_scope_produce_zero_duplicate_ids() {
    let mut ui = Ui::headless().expect("headless ui");
    let input = Input::new((640.0, 480.0), 1.0 / 60.0);
    let items = [(10u64, "Same"), (20u64, "Same"), (30u64, "Same")];

    ui.frame(&input, |f| {
        f.column().show(|f| {
            f.for_each(
                items,
                |(id, _)| *id,
                |f, (_, label)| {
                    let _ = f.button(label);
                },
            );
            f.caller_scope(|f| {
                let _ = f.button("Same");
            });
            f.caller_scope(|f| {
                let _ = f.button("Same");
            });
        });
    });

    let stats = ui.stats();
    assert_eq!(stats.duplicate_count, 0);
}

#[test]
fn reactive_memo_view_tracks_signal_version_automatically() {
    use std::cell::Cell;
    use std::rc::Rc;

    let mut ui = Ui::headless().expect("headless ui");
    let mut input = Input::new((640.0, 480.0), 1.0 / 60.0);
    input.set_cursor(600.0, 450.0);

    let (count, set_count) = crate::reactive::create_signal(1u32);
    let renders = Rc::new(Cell::new(0u32));

    struct CountingView {
        renders: Rc<Cell<u32>>,
        count: crate::reactive::ReadSignal<u32>,
    }
    impl crate::view::View for CountingView {
        fn render(&self, frame: &mut Frame<'_>) {
            self.renders.set(self.renders.get() + 1);
            frame.label(&format!("count={}", self.count.get_untracked()));
        }
    }

    let memo = crate::view::MemoView::reactive(
        "reactive-panel",
        vec![count.version_handle()],
        CountingView {
            renders: renders.clone(),
            count: count.clone(),
        },
    );

    ui.frame(&input, |f| crate::view::View::render(&memo, f));
    assert_eq!(renders.get(), 1);

    // Clean frame: signal unchanged -> skipped!
    ui.frame(&input, |f| crate::view::View::render(&memo, f));
    assert_eq!(renders.get(), 1);

    // Mutate signal -> version bumps automatically -> rebuilds!
    set_count.set(2);
    ui.frame(&input, |f| crate::view::View::render(&memo, f));
    assert_eq!(renders.get(), 2);
}

#[test]
#[should_panic(expected = "duplicate sibling ID")]
fn panic_on_duplicate_id_catches_collisions() {
    let mut ui = Ui::headless().expect("headless ui");
    ui.set_panic_on_duplicate_id(true);
    let input = Input::new((640.0, 480.0), 1.0 / 60.0);
    ui.frame(&input, |f| {
        f.column().show(|f| {
            let _ = f.button("Same");
            let _ = f.button("Same");
        });
    });
}
