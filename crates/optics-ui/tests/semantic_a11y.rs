use optics_ui::{A11yRole, Input, TextBuf, Ui, a11y_flags};

#[test]
fn snapshot_accessibility_nodes_reflect_widgets_and_state() {
    let mut ui = Ui::headless().expect("create headless ui");
    let mut input = Input::default();
    input.set_display_size(640.0, 480.0);
    input.set_dt(1.0 / 60.0);

    let mut checked = true;
    let mut text = TextBuf::new(64, "hello");

    ui.frame(&input, |f| {
        f.column().gap(8.0).show(|f| {
            f.label("Header");
            let _ = f.button("Apply");
            let _ = f.checkbox("Enable feature", &mut checked);
            let _ = f
                .field("username", &mut text)
                .placeholder("Username")
                .show();
        });
    });

    let snap = ui.snapshot().expect("capture immutable snapshot");
    let nodes = snap.accessibility_nodes();
    assert!(!nodes.is_empty(), "expected non-empty accessibility tree");

    let btn = nodes
        .iter()
        .find(|n| n.role == A11yRole::Button && n.name.as_deref() == Some("Apply"))
        .expect("Apply button missing from snapshot a11y tree");
    assert!(btn.bounds.w > 0.0 && btn.bounds.h > 0.0);

    let cb = nodes
        .iter()
        .find(|n| n.role == A11yRole::Checkbox && n.name.as_deref() == Some("Enable feature"))
        .expect("checkbox missing from snapshot a11y tree");
    assert_ne!(
        cb.flags & a11y_flags::CHECKED,
        0,
        "checked checkbox must expose CHECKED flag"
    );

    let field = nodes
        .iter()
        .find(|n| n.role == A11yRole::TextField)
        .expect("text field missing from snapshot a11y tree");
    assert_eq!(field.value.as_deref(), Some("hello"));
    assert!(field.bounds.w > 0.0 && field.bounds.h > 0.0);
}
