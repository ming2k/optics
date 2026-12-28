//! Custom font family registration tests (ADR-0208).

use optics_ui::{FontFaceDesc, FontFamily, Input, Ui};
use std::path::PathBuf;

fn find_system_ttf() -> Option<PathBuf> {
    let candidates = [
        "/usr/share/fonts/TTF/DejaVuSerif.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/inter/Inter-Regular.ttf",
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

fn synth_ttf(codepoint: u16, advance: u16) -> Vec<u8> {
    fn push_u16(out: &mut Vec<u8>, v: u16) {
        out.extend_from_slice(&v.to_be_bytes());
    }
    fn push_i16(out: &mut Vec<u8>, v: i16) {
        out.extend_from_slice(&v.to_be_bytes());
    }
    fn push_u32(out: &mut Vec<u8>, v: u32) {
        out.extend_from_slice(&v.to_be_bytes());
    }

    let mut os2 = Vec::new();
    push_u16(&mut os2, 0);
    push_i16(&mut os2, advance as i16);
    push_u16(&mut os2, 400);
    push_u16(&mut os2, 5);
    push_u16(&mut os2, 0);
    for _ in 0..11 {
        push_i16(&mut os2, 0);
    }
    os2.extend_from_slice(&[0u8; 10]);
    for _ in 0..4 {
        push_u32(&mut os2, 0);
    }
    os2.extend_from_slice(b"OPT ");
    push_u16(&mut os2, 0x0040);
    push_u16(&mut os2, codepoint);
    push_u16(&mut os2, codepoint);
    push_i16(&mut os2, 800);
    push_i16(&mut os2, -200);
    push_i16(&mut os2, 0);
    push_u16(&mut os2, 800);
    push_u16(&mut os2, 200);

    let mut cmap = Vec::new();
    push_u16(&mut cmap, 0);
    push_u16(&mut cmap, 1);
    push_u16(&mut cmap, 3);
    push_u16(&mut cmap, 1);
    push_u32(&mut cmap, 12);
    push_u16(&mut cmap, 4);
    push_u16(&mut cmap, 32);
    push_u16(&mut cmap, 0);
    push_u16(&mut cmap, 4);
    push_u16(&mut cmap, 4);
    push_u16(&mut cmap, 1);
    push_u16(&mut cmap, 0);
    push_u16(&mut cmap, codepoint);
    push_u16(&mut cmap, 0xFFFF);
    push_u16(&mut cmap, 0);
    push_u16(&mut cmap, codepoint);
    push_u16(&mut cmap, 0xFFFF);
    push_i16(&mut cmap, 1i16.wrapping_sub(codepoint as i16));
    push_i16(&mut cmap, 1);
    push_u16(&mut cmap, 0);
    push_u16(&mut cmap, 0);

    let mut glyf = Vec::new();
    push_i16(&mut glyf, 1);
    push_i16(&mut glyf, 0);
    push_i16(&mut glyf, 0);
    push_i16(&mut glyf, advance as i16);
    push_i16(&mut glyf, 700);
    push_u16(&mut glyf, 3);
    push_u16(&mut glyf, 0);
    glyf.extend_from_slice(&[0x01, 0x01, 0x01, 0x01]);
    push_i16(&mut glyf, 0);
    push_i16(&mut glyf, advance as i16);
    push_i16(&mut glyf, 0);
    push_i16(&mut glyf, -(advance as i16));
    push_i16(&mut glyf, 0);
    push_i16(&mut glyf, 0);
    push_i16(&mut glyf, 700);
    push_i16(&mut glyf, 0);
    let glyf_words = (glyf.len() / 2) as u16;

    let mut head = Vec::new();
    push_u32(&mut head, 0x0001_0000);
    push_u32(&mut head, 0x0001_0000);
    push_u32(&mut head, 0);
    push_u32(&mut head, 0x5F0F_3CF5);
    push_u16(&mut head, 0x000B);
    push_u16(&mut head, 1000);
    head.extend_from_slice(&[0u8; 16]);
    push_i16(&mut head, 0);
    push_i16(&mut head, -200);
    push_i16(&mut head, advance as i16);
    push_i16(&mut head, 800);
    push_u16(&mut head, 0);
    push_u16(&mut head, 8);
    push_i16(&mut head, 2);
    push_i16(&mut head, 0);
    push_i16(&mut head, 0);

    let mut hhea = Vec::new();
    push_u32(&mut hhea, 0x0001_0000);
    push_i16(&mut hhea, 800);
    push_i16(&mut hhea, -200);
    push_i16(&mut hhea, 0);
    push_u16(&mut hhea, advance);
    push_i16(&mut hhea, 0);
    push_i16(&mut hhea, 0);
    push_i16(&mut hhea, advance as i16);
    push_i16(&mut hhea, 1);
    push_i16(&mut hhea, 0);
    push_i16(&mut hhea, 0);
    for _ in 0..4 {
        push_i16(&mut hhea, 0);
    }
    push_i16(&mut hhea, 0);
    push_u16(&mut hhea, 2);

    let mut hmtx = Vec::new();
    push_u16(&mut hmtx, 600);
    push_i16(&mut hmtx, 0);
    push_u16(&mut hmtx, advance);
    push_i16(&mut hmtx, 0);

    let mut loca = Vec::new();
    push_u16(&mut loca, 0);
    push_u16(&mut loca, 0);
    push_u16(&mut loca, glyf_words);

    let mut maxp = Vec::new();
    push_u32(&mut maxp, 0x0001_0000);
    push_u16(&mut maxp, 2);
    push_u16(&mut maxp, 4);
    push_u16(&mut maxp, 1);
    for _ in 0..11 {
        push_u16(&mut maxp, 0);
    }

    let mut name = Vec::new();
    push_u16(&mut name, 0);
    push_u16(&mut name, 0);
    push_u16(&mut name, 6);

    let mut post = Vec::new();
    push_u32(&mut post, 0x0003_0000);
    post.extend_from_slice(&[0u8; 28]);

    let tables: [([u8; 4], Vec<u8>); 10] = [
        (*b"OS/2", os2),
        (*b"cmap", cmap),
        (*b"glyf", glyf),
        (*b"head", head),
        (*b"hhea", hhea),
        (*b"hmtx", hmtx),
        (*b"loca", loca),
        (*b"maxp", maxp),
        (*b"name", name),
        (*b"post", post),
    ];

    let mut out = Vec::new();
    push_u32(&mut out, 0x0001_0000);
    push_u16(&mut out, tables.len() as u16);
    push_u16(&mut out, 128);
    push_u16(&mut out, 3);
    push_u16(&mut out, 32);

    let mut offset = 12 + tables.len() * 16;
    for (tag, data) in &tables {
        out.extend_from_slice(tag);
        push_u32(&mut out, 0);
        push_u32(&mut out, offset as u32);
        push_u32(&mut out, data.len() as u32);
        offset += (data.len() + 3) & !3;
    }
    for (_, data) in &tables {
        out.extend_from_slice(data);
        while out.len() % 4 != 0 {
            out.push(0);
        }
    }
    out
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
    // Built-in and stale custom handles are safe no-ops on unregister.
    ui.unregister_font_family(FontFamily::Sans);
    ui.unregister_font_family(FontFamily::Serif);
    ui.unregister_font_family(FontFamily::Mono);
    ui.unregister_font_family(FontFamily::Custom(0x104));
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

        // Mid-frame registration and unregistration parity with `Ui`.
        let mid_frame = frame
            .register_font(&bytes, FontFamily::Sans)
            .expect("register custom font mid-frame");
        assert_ne!(mid_frame, custom);
        frame.text("Mid-frame").family(mid_frame).size(20.0).show();
        frame.unregister_font_family(mid_frame);
    });
    assert!(ui.stats().overflow.is_empty());
}

#[test]
fn unregister_recycles_slots_with_generational_handles_and_chains_fallback() {
    let font_a = synth_ttf(b'A' as u16, 500);
    let font_wide = synth_ttf(0xE001, 2000);
    let font_narrow = synth_ttf(0xE001, 400);

    let mut ui = Ui::headless().expect("create headless ui");
    let input = Input::new((640.0, 240.0), 1.0 / 60.0);

    // Exceed the 16-slot ceiling by registering and unregistering 24 times,
    // alternating wide (2000 upem) and narrow (400 upem) faces to prove
    // generational uniqueness and cache invalidation on recycled slots.
    let mut seen = std::collections::HashSet::new();
    let mut last_stale = FontFamily::Sans;
    for iter in 0..24 {
        let use_wide = iter % 2 == 0;
        let bytes = if use_wide { &font_wide } else { &font_narrow };
        let fam = ui
            .register_font(bytes, FontFamily::Sans)
            .expect("slot must recycle after unregister");
        assert!(seen.insert(fam), "recycled handle aliased {fam:?}");
        ui.frame(&input, |frame| {
            frame.set_text_family(fam);
            let m = frame.measure_text("\u{E001}", 100.0);
            let expected = if use_wide { 200.0 } else { 40.0 };
            assert!(
                (m.width - expected).abs() < 2.0,
                "iter {iter}: expected ~{expected}px, got {}",
                m.width
            );
            frame.unregister_font_family(fam);
            // Unregistering the active family resets text_family cleanly.
            assert_eq!(frame.text_family(), FontFamily::Sans);
        });
        last_stale = fam;
    }

    // Stale handle is rejected as a fallback target.
    assert!(ui.register_font(&font_a, last_stale).is_err());

    // Ordered custom fallback chain: primary(A=500) -> middle(E001=2000) -> tail(E001=400) -> Sans.
    let tail = ui
        .register_font(&font_narrow, FontFamily::Sans)
        .expect("register tail");
    let middle = ui.register_font(&font_wide, tail).expect("register middle");
    let primary = ui.register_font(&font_a, middle).expect("register primary");

    // Verify retained memo subtree hits on steady state AND recomputes layout
    // width when mid-chain `middle` is unregistered while keeping `primary`.
    let mut rebuilt = false;
    ui.frame(&input, |frame| {
        frame.set_text_family(primary);
        let measured = frame.measure_text("A\u{E001}", 100.0);
        assert!(
            (measured.width - 250.0).abs() < 2.0,
            "got {}",
            measured.width
        );
        rebuilt = frame.memo("chained-label", 1, |frame| {
            frame.text("A\u{E001}").size(100.0).show();
        });
    });
    assert!(rebuilt, "initial memo build must execute body");
    let before_snap = ui.snapshot().expect("snapshot before splice");
    let before_w = before_snap
        .accessibility_nodes()
        .iter()
        .find(|n| n.name.as_deref() == Some("A\u{E001}"))
        .expect("label node before splice")
        .bounds
        .w;
    assert!(
        (before_w - 250.0).abs() < 4.0,
        "expected memoized label ~250px before splice, got {before_w}"
    );

    ui.frame(&input, |frame| {
        frame.set_text_family(primary);
        rebuilt = frame.memo("chained-label", 1, |frame| {
            frame.text("A\u{E001}").size(100.0).show();
        });
    });
    assert!(!rebuilt, "steady frame must hit retained memo cache");

    // Unregistering `middle` splices primary -> tail (400 upem) AND bumps
    // `ui->font_epoch`, forcing the memoized subtree to rebuild to ~90px.
    ui.unregister_font_family(middle);
    ui.frame(&input, |frame| {
        frame.set_text_family(primary);
        let measured = frame.measure_text("A\u{E001}", 100.0);
        assert!(
            (measured.width - 90.0).abs() < 2.0,
            "got {}",
            measured.width
        );
        rebuilt = frame.memo("chained-label", 1, |frame| {
            frame.text("A\u{E001}").size(100.0).show();
        });
    });
    assert!(rebuilt, "unregistering fallback must invalidate memo cache");
    let after_snap = ui.snapshot().expect("snapshot after splice");
    let after_w = after_snap
        .accessibility_nodes()
        .iter()
        .find(|n| n.name.as_deref() == Some("A\u{E001}"))
        .expect("label node after splice")
        .bounds
        .w;
    assert!(
        (after_w - 90.0).abs() < 4.0,
        "expected memoized label ~90px after splice, got {after_w}"
    );

    ui.unregister_font_family(tail);
    ui.unregister_font_family(primary);
    assert!(ui.stats().overflow.is_empty());
}
