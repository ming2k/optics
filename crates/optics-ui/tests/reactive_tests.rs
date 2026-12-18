//! Tests for fine-grained reactivity and declarative retained views.

use optics_ui::reactive::{create_effect, create_effect_scoped, create_memo, create_signal};
use optics_ui::view::{View, dyn_button, dyn_label, h_stack, v_stack};
use std::cell::{Cell, RefCell};
use std::rc::Rc;

#[test]
fn signal_and_effect_propagation() {
    let (count, set_count) = create_signal(0);
    let log = Rc::new(RefCell::new(Vec::new()));

    let log_clone = log.clone();
    create_effect(move || {
        log_clone.borrow_mut().push(count.get());
    });

    assert_eq!(*log.borrow(), vec![0]);

    set_count.set(1);
    set_count.set(2);
    set_count.update(|c| *c += 10);

    assert_eq!(*log.borrow(), vec![0, 1, 2, 12]);
}

#[test]
fn memo_computation_tracks_dependencies() {
    let (first, set_first) = create_signal("Hello".to_string());
    let (last, set_last) = create_signal("World".to_string());

    let full_name = create_memo(move || format!("{} {}", first.get(), last.get()));

    assert_eq!(full_name.get(), "Hello World");

    set_last.set("Optics".to_string());
    assert_eq!(full_name.get(), "Hello Optics");

    set_first.set("Muta".to_string());
    assert_eq!(full_name.get(), "Muta Optics");
}

#[test]
fn declarative_retained_view_tree_updates_with_signals() {
    let mut ui = optics_ui::Ui::headless().expect("headless ui");
    let input = optics_ui::Input::new((800.0, 600.0), 1.0 / 60.0);

    let (counter, set_counter) = create_signal(0);
    let label = dyn_label(move || format!("Counter: {}", counter.get()));
    assert_eq!(label.current_text(), "Counter: 0");

    // Update signal before building the tree and verify ReactiveLabel propagates it.
    set_counter.set(42);
    assert_eq!(label.current_text(), "Counter: 42");

    // Build the declarative tree ONCE!
    let app_view = v_stack().child(label).child(
        h_stack()
            .child(dyn_button("+1", {
                let set_counter = set_counter.clone();
                move || set_counter.update(|c| *c += 1)
            }))
            .child(dyn_button("Reset", {
                let set_counter = set_counter.clone();
                move || set_counter.set(0)
            })),
    );

    // Frame 1
    ui.frame(&input, |frame| {
        app_view.render(frame);
    });

    // Update signal again and re-render
    set_counter.set(99);
    ui.frame(&input, |frame| {
        app_view.render(frame);
    });
}

#[test]
fn conditional_dependencies_retrack_on_branch_switch() {
    let (use_b, set_use_b) = create_signal(false);
    let (a, set_a) = create_signal(1);
    let (b, set_b) = create_signal(100);
    let seen = Rc::new(RefCell::new(Vec::new()));

    let seen_clone = seen.clone();
    let _handle = create_effect_scoped(move || {
        let v = if use_b.get() { b.get() } else { a.get() };
        seen_clone.borrow_mut().push(v);
    });

    assert_eq!(*seen.borrow(), vec![1]);
    set_a.set(2);
    assert_eq!(*seen.borrow(), vec![1, 2]);

    // Switch branch to `b`, then mutate `b`: must re-track and observe `b`.
    set_use_b.set(true);
    assert_eq!(*seen.borrow(), vec![1, 2, 100]);
    set_b.set(200);
    assert_eq!(*seen.borrow(), vec![1, 2, 100, 200]);
}

#[test]
fn dropping_scoped_effect_unsubscribes() {
    let (val, set_val) = create_signal(0);
    let runs = Rc::new(Cell::new(0usize));

    let runs_clone = runs.clone();
    let handle = create_effect_scoped(move || {
        let _ = val.get();
        runs_clone.set(runs_clone.get() + 1);
    });
    assert_eq!(runs.get(), 1);

    set_val.set(1);
    assert_eq!(runs.get(), 2);

    drop(handle);
    set_val.set(2);
    assert_eq!(runs.get(), 2);
}
