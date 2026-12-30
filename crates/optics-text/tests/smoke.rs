//! External-crate smoke test for `optics-text` public re-exports.

#![deny(rust_2018_idioms)]

#[test]
fn reexported_gfx_is_reachable() {
    assert_eq!(optics_text::version(), env!("CARGO_PKG_VERSION"));
    assert_eq!(optics_text::version(), optics_text::gfx::version());
    assert_eq!(
        optics_text::version_number(),
        optics_text::gfx::version_number()
    );
}

#[test]
fn language_returns_owned_string_without_aliasing() {
    let text = optics_text::Text::measure_only().expect("headless text context");
    assert_eq!(text.language(), None);

    text.set_language(Some("zh-Hans"));
    let first = text.language();
    assert_eq!(first.as_deref(), Some("zh-Hans"));

    // Mutating the language tag while holding `first` must remain sound and
    // leave `first` intact (owned String, not an aliased borrow).
    text.set_language(Some("ja"));
    assert_eq!(first.as_deref(), Some("zh-Hans"));
    assert_eq!(text.language().as_deref(), Some("ja"));

    text.set_language(None);
    assert_eq!(text.language(), None);
}
