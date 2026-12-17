//! Custom font family registration tests (ADR-0208).

use optics_ui::{FontFaceDesc, FontFamily, Input, Ui};
use std::path::PathBuf;

fn find_system_ttf() -> Option<PathBuf> {
    let candidates = [
        "/usr/share/fonts/TTF/DejaVuSerif.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/noto/NotoSerif-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    ];
    for p in candidates {
        let path = PathBuf::from(p);
        if path.is_file() {
            return Some(path);
        }
    }
    None
}

#[test]
fn register_font_rejects_empty_and_corrupt_bytes() {
    let mut ui = Ui::headless().expect("create headless ui");
    assert!(ui.register_font_family(&[], FontFamily::Sans).is_err());
    assert!(ui.register_font(&[], FontFamily::Sans).is_err());
    assert!(
        ui.register_font(b"not a valid truetype font", FontFamily::Serif)
            .is_err()
    );
}

#[test]
fn register_font_family_measures_and_renders_mixed_scripts() {
    let Some(font_path) = find_system_ttf() else {
        return;
    };
    let bytes = std::fs::read(&font_path).expect("read system ttf");
    let mut ui = Ui::headless().expect("create headless ui");

    let custom = ui
        .register_font_family(
            &[FontFaceDesc::new(&bytes).with_weight(400.0)],
            FontFamily::Serif,
        )
        .expect("register custom font family");
    assert!(matches!(custom, FontFamily::Custom(id) if id >= 4));

    let input = Input::new((640.0, 240.0), 1.0 / 60.0);
    ui.frame(&input, |frame| {
        let before = frame.text_family();
        frame.set_text_family(custom);
        assert_eq!(frame.text_family(), custom);
        let m = frame.measure_text("Whenever It Rains · 情花", 26.0);
        assert!(m.width > 0.0 && m.height > 0.0);
        frame.set_text_family(before);

        // LabelBuilder::family scopes the custom family cleanly without leaking.
        frame
            .text("Whenever It Rains · 情花")
            .family(custom)
            .size(26.0)
            .show();
        assert_eq!(frame.text_family(), before);

        // Mid-frame registration parity with `Frame::register_icon`.
        let mid_frame = frame
            .register_font(&bytes, FontFamily::Sans)
            .expect("register custom font mid-frame");
        assert_ne!(mid_frame, custom);
        frame.text("Mid-frame").family(mid_frame).size(20.0).show();
    });
    assert!(ui.stats().overflow.is_empty());
}
