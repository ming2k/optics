//! Headless software-canvas smoke test: exercises the CPU backend end to end
//! from the safe Rust API with no GPU, device, or window.

use optics_gfx::{
    Arena, Brush, Canvas, CanvasPassOptions, CornerRadii, Encoder, FillRule, GradientStop, Path,
    StrokeStyle, Target, rgba,
};

#[test]
fn cpu_canvas_renders_and_reads_back() {
    let mut c = Canvas::new_cpu(64, 64, 1.0).expect("create CPU canvas");

    let black = rgba(0, 0, 0, 255);
    let red = rgba(255, 0, 0, 255);

    let session = c
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(black),
                ..Default::default()
            },
        )
        .expect("begin");
    session.fill_rrect(8.0, 8.0, 48.0, 48.0, 12.0, 0.0, red);
    session.end().expect("end checked CPU pass");

    let (w, h, stride, px) = c.read_pixels().expect("CPU backend exposes pixels");
    assert_eq!((w, h), (64, 64));
    assert_eq!(stride, 64 * 4);

    // Centre is inside the rounded rect → opaque red.
    let center = 32 * stride as usize + 32 * 4;
    assert!(px[center] > 250, "center R = {}", px[center]);
    assert!(px[center + 1] < 5 && px[center + 2] < 5);
    assert!(px[center + 3] > 250, "center A = {}", px[center + 3]);

    // A far corner is outside the rounded corner → cleared black.
    let corner = stride as usize + 4;
    assert!(px[corner] < 5 && px[corner + 3] > 250);
}

#[test]
fn unified_factory_selects_cpu() {
    // The Skia-style path: begin_frame(None, ..) drives a CPU canvas.
    let mut c = Canvas::new_cpu(32, 32, 1.0).unwrap();
    let session = c
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(rgba(0, 0, 0, 255)),
                ..Default::default()
            },
        )
        .unwrap();
    session.fill_rect(0.0, 0.0, 32.0, 32.0, rgba(0, 0, 255, 255));
    session.end().unwrap();
    let (_, _, stride, px) = c.read_pixels().unwrap();
    let p = 16 * stride as usize + 16 * 4;
    assert!(px[p + 2] > 250 && px[p] < 5); // blue
}

#[test]
fn rgba_blends_translucent_colours_in_linear_space() {
    let mut c = Canvas::new_cpu(1, 1, 1.0).unwrap();
    let session = c
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(rgba(0, 0, 0, 255)),
                ..Default::default()
            },
        )
        .unwrap();
    session.fill_rect(0.0, 0.0, 1.0, 1.0, rgba(255, 255, 255, 32));
    session.end().unwrap();
    let (_, _, _, pixels) = c.read_pixels().expect("CPU readback");
    // ADR-0069: blending happens in the linear-light working space, so the
    // result is sRGB-encoded on output: srgb_encode(32/255) * 255 ~= 99,
    // not the 32 of the old gamma-space pipeline.
    assert!(
        (95..=103).contains(&pixels[0]),
        "translucent white over black should encode linear 32/255 to ~99, got {}",
        pixels[0]
    );
    assert_eq!(pixels[0], pixels[1]);
    assert_eq!(pixels[1], pixels[2]);
    assert_eq!(pixels[3], 255);
}

#[test]
fn safe_radial_gradient_reaches_canvas_backend() {
    let mut c = Canvas::new_cpu(32, 32, 1.0).unwrap();
    let session = c
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(rgba(0, 0, 0, 255)),
                ..Default::default()
            },
        )
        .unwrap();
    session.fill_rect_radial_gradient(
        (0.0, 0.0, 32.0, 32.0),
        (16.0, 16.0),
        16.0,
        &[
            GradientStop::new(0.0, rgba(255, 64, 32, 255)),
            GradientStop::new(1.0, rgba(255, 64, 32, 0)),
        ],
    );
    session.end().unwrap();
    let (_, _, stride, pixels) = c.read_pixels().expect("CPU readback");
    let center = 16 * stride as usize + 16 * 4;
    let corner = stride as usize + 4;
    assert!(pixels[center] > 200, "gradient center should be red");
    assert!(pixels[corner] < 20, "gradient corner should fade to black");
}

#[test]
fn radial_gradient_follows_canvas_transform() {
    // Under a 2x canvas transform the gradient geometry must be evaluated in
    // framebuffer pixel space: centre (32,32) radius 16 becomes centre (64,64)
    // radius 32. Regression test for build_push copying gradient parameters
    // without applying the canvas transform.
    let mut c = Canvas::new_cpu(128, 128, 1.0).unwrap();
    let session = c
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(rgba(0, 0, 0, 255)),
                ..Default::default()
            },
        )
        .unwrap();
    session.save();
    session.scale(2.0, 2.0);
    session.fill_rect_radial_gradient(
        (0.0, 0.0, 64.0, 64.0),
        (32.0, 32.0),
        16.0,
        &[
            GradientStop::new(0.0, rgba(255, 64, 32, 255)),
            GradientStop::new(1.0, rgba(255, 64, 32, 0)),
        ],
    );
    session.restore();
    session.end().unwrap();
    let (_, _, stride, pixels) = c.read_pixels().expect("CPU readback");
    let scaled_center = 64 * stride as usize + 64 * 4;
    let unscaled_center = 32 * stride as usize + 32 * 4;
    assert!(
        pixels[scaled_center] > 200,
        "gradient should centre at (64,64) after scaling, R = {}",
        pixels[scaled_center]
    );
    assert!(
        pixels[unscaled_center] < 20,
        "unscaled position (32,32) should fade out, R = {}",
        pixels[unscaled_center]
    );
}

#[test]
fn linear_gradient_follows_canvas_transform() {
    // from (0,0) to (64,0) under a 2x transform spans device x 0..=128.
    let mut c = Canvas::new_cpu(128, 128, 1.0).unwrap();
    let session = c
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(rgba(0, 0, 0, 255)),
                ..Default::default()
            },
        )
        .unwrap();
    session.save();
    session.scale(2.0, 2.0);
    session.fill_rect_linear_gradient(
        (0.0, 0.0, 64.0, 64.0),
        (0.0, 0.0),
        (64.0, 0.0),
        &[
            GradientStop::new(0.0, rgba(255, 0, 0, 255)),
            GradientStop::new(1.0, rgba(255, 0, 0, 0)),
        ],
    );
    session.restore();
    session.end().unwrap();
    let (_, _, stride, pixels) = c.read_pixels().expect("CPU readback");
    let near_start = 64 * stride as usize + 8 * 4;
    let mid = 64 * stride as usize + 64 * 4;
    assert!(
        pixels[near_start] > 200,
        "device x=8 should still be near full red, R = {}",
        pixels[near_start]
    );
    assert!(
        (183..=192).contains(&pixels[mid]),
        // ADR-0069: stops interpolate in linear light, so the midpoint is
        // linear 0.5, sRGB-encoded to ~187 on output (not the ~128 of the
        // old gamma-space pipeline).
        "device x=64 should sit mid-gradient, R = {}",
        pixels[mid]
    );
}

#[test]
fn recorded_gradient_paths_keep_local_coordinates_and_outlive_the_arena() {
    let red = rgba(255, 0, 0, 255);
    let blue = rgba(0, 0, 255, 255);
    let mut enc = Encoder::new().unwrap();
    enc.translate(4.0, 4.0);
    {
        let arena = Arena::with_capacity(8192).unwrap();
        let stops = [GradientStop::new(0.0, red), GradientStop::new(1.0, blue)];
        let fill = Brush::linear_gradient((0.0, 0.0), (32.0, 0.0), &stops);
        let rect = Path::new(&arena).unwrap();
        rect.add_rect(0.0, 0.0, 32.0, 12.0)
            .add_rect(3.0, 4.0, 6.0, 4.0);
        enc.fill_path(&rect, FillRule::EvenOdd, &fill);

        let stroke = Brush::radial_gradient((16.0, 20.0), 12.0, &stops);
        let line = Path::new(&arena).unwrap();
        line.move_to(0.0, 20.0).line_to(32.0, 20.0);
        enc.stroke_path(
            &line,
            StrokeStyle {
                width: 4.0,
                ..Default::default()
            },
            &stroke,
        );
    }
    let list = enc.finish().unwrap();
    let mut c = Canvas::new_cpu(80, 64, 2.0).unwrap();
    let session = c
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(0),
                ..Default::default()
            },
        )
        .unwrap();
    session.submit_display_list(&list).unwrap();
    session.end().unwrap();
    let px = c.pixels().unwrap();
    let at = |x: usize, y: usize| &px[(y * 80 + x) * 4..][..4];
    assert!(at(10, 20)[0] > 240);
    assert_eq!(at(20, 20)[3], 0); // even-odd hole
    assert!(at(70, 20)[2] > 240);
    assert!(at(40, 48)[0] > 240);
    assert!(at(66, 48)[2] > 240);
    assert_eq!(at(40, 41)[3], 0); // above the stroke
}

#[test]
fn gradient_ignores_stops_beyond_the_inline_limit() {
    let red = rgba(255, 0, 0, 255);
    let mut stops = [GradientStop::new(0.0, red); 9];
    stops[8] = GradientStop::new(0.1, rgba(0, 0, 255, 255));
    let mut c = Canvas::new_cpu(8, 8, 1.0).unwrap();
    let session = c.begin_session((), CanvasPassOptions::default()).unwrap();
    session.fill_rect_linear_gradient((0.0, 0.0, 8.0, 8.0), (0.0, 0.0), (8.0, 0.0), &stops);
    session.end().unwrap();
    assert_eq!(&c.pixels().unwrap()[4 * 7..4 * 8], &[255, 0, 0, 255]);
}

#[test]
fn borrowed_pixels_follow_the_canvas_and_owned_snapshots_survive_redraw() {
    let mut canvas = Canvas::new_cpu(3, 2, 1.0).unwrap();
    let clear = |canvas: &mut Canvas, color| {
        canvas
            .begin_session(
                (),
                CanvasPassOptions {
                    clear: Some(color),
                    ..Default::default()
                },
            )
            .unwrap()
            .end()
            .unwrap();
    };
    clear(&mut canvas, rgba(255, 0, 0, 255));
    let (w, h, stride, snapshot) = canvas.read_pixels().unwrap();
    assert_eq!((w, h, stride), (3, 2, 12));
    let borrowed = canvas.pixels().unwrap();
    assert_eq!(borrowed, snapshot);
    assert_ne!(borrowed.as_ptr(), snapshot.as_ptr());

    clear(&mut canvas, rgba(0, 0, 255, 255));
    assert_eq!(canvas.pixels().unwrap(), [0, 0, 255, 255].repeat(6));
    assert_eq!(snapshot, [255, 0, 0, 255].repeat(6));
}

#[test]
fn canvas_session_renders_to_cpu_target() {
    let mut target = Target::create_cpu(32, 32).expect("create CPU target");
    let mut c = Canvas::new_cpu(32, 32, 1.0).expect("create CPU canvas");

    let green = rgba(0, 255, 0, 255);
    let red = rgba(255, 0, 0, 255);

    let session = c
        .begin_session(
            &mut target,
            CanvasPassOptions {
                clear: Some(green),
                ..Default::default()
            },
        )
        .expect("begin session");
    session.fill_rect(8.0, 8.0, 16.0, 16.0, red);
    session.end().expect("end session cleanly");

    let pixels = target.cpu_pixels().expect("read CPU target pixels");
    assert_eq!(pixels.len(), 32 * 32 * 4);

    // Corner at (0, 0) should be cleared green
    assert_eq!(&pixels[..4], &[0, 255, 0, 255]);

    // Center at (16, 16) should be filled red
    let center_idx = (16 * 32 + 16) * 4;
    assert_eq!(&pixels[center_idx..center_idx + 4], &[255, 0, 0, 255]);
}

#[test]
fn encoder_display_list_playback_to_target() {
    let mut target = Target::create_cpu(32, 32).expect("create CPU target");
    let mut c = Canvas::new_cpu(32, 32, 1.0).expect("create CPU canvas");

    let mut enc = Encoder::new().expect("create encoder");
    enc.save_layer(None, 0.5);
    enc.translate(4.0, 4.0);
    enc.clip_rect((0.0, 0.0, 16.0, 16.0));
    enc.restore();
    let dl = enc.finish().expect("finish display list");

    assert!(dl.command_count() >= 4);
    assert!(dl.size() > 0);

    let cloned_dl = dl.clone();
    drop(dl);

    let session = c
        .begin_session(
            &mut target,
            CanvasPassOptions {
                clear: Some(rgba(0, 0, 0, 255)),
                ..Default::default()
            },
        )
        .expect("begin session");
    session
        .submit_display_list(&cloned_dl)
        .expect("submit display list");
    session.end().expect("end session");

    let pixels = target.cpu_pixels().expect("read CPU target pixels");
    assert_eq!(pixels.len(), 32 * 32 * 4);
}

#[test]
fn per_corner_squircle_rrect_and_path_agree() {
    // Quarter-squircle [0, 0, 24, 0] in a 24x24 box: crisp top-left, curved bottom-right.
    let radii = CornerRadii::new(0.0, 0.0, 24.0, 0.0);
    assert_eq!(radii.normalize(24.0, 24.0), radii);
    assert_eq!(
        CornerRadii::uniform(f32::MAX).normalize(100.0, 20.0),
        CornerRadii::uniform(10.0)
    );

    let mut c_sdf = Canvas::new_cpu(32, 32, 1.0).unwrap();
    let white = rgba(255, 255, 255, 255);
    let session = c_sdf
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(0),
                ..Default::default()
            },
        )
        .unwrap();
    session.fill_rrect(0.0, 0.0, 24.0, 24.0, radii, 0.6, white);
    session.end().unwrap();

    let mut c_path = Canvas::new_cpu(32, 32, 1.0).unwrap();
    let arena = Arena::with_capacity(8192).unwrap();
    let path = Path::new(&arena).unwrap();
    path.add_rrect(0.0, 0.0, 24.0, 24.0, radii, 0.6);
    let session = c_path
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(0),
                ..Default::default()
            },
        )
        .unwrap();
    session.fill_path(&path, FillRule::NonZero, &Brush::solid(white));
    session.end().unwrap();

    let (_, _, s1, p1) = c_sdf.read_pixels().unwrap();
    let (_, _, s2, p2) = c_path.read_pixels().unwrap();
    assert_eq!(p1[3], 255);
    assert_eq!(p1[22 * s1 as usize + 22 * 4 + 3], 0);
    for y in 0..32usize {
        for x in 0..32usize {
            let a = p1[y * s1 as usize + x * 4 + 3];
            let b = p2[y * s2 as usize + x * 4 + 3];
            assert!(
                !((a == 255 && b == 0) || (a == 0 && b == 255)),
                "SDF/path disagreement at ({x}, {y}): sdf={a}, path={b}"
            );
        }
    }
}

#[test]
fn save_layer_rrect_clips_asymmetric_squircle_at_hidpi() {
    use optics_gfx::{CornerRadii, Encoder};

    let mut enc = Encoder::new().expect("encoder");
    let radii = CornerRadii {
        tl: 20.0,
        tr: 0.0,
        br: 0.0,
        bl: 0.0,
    };
    enc.save_layer_rrect((8.0, 6.0, 48.0, 48.0), 1.0, radii, 0.65);
    enc.fill_rect(8.0, 6.0, 48.0, 48.0, rgba(255, 32, 32, 255));
    enc.restore();
    let dl = enc.finish().expect("finish display list");

    // Render at 2x DPI to verify physical-pixel scaling of offset bounds + radii.
    let mut c = Canvas::new_cpu(128, 128, 2.0).expect("cpu canvas");
    let session = c
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(rgba(0, 0, 0, 255)),
                ..Default::default()
            },
        )
        .expect("begin session");
    session
        .submit_display_list(&dl)
        .expect("submit display list");
    session.end().expect("end session");

    let (_, _, stride, px) = c.read_pixels().expect("read pixels");
    let stride = stride as usize;
    let at = |x: usize, y: usize| -> [u8; 4] {
        let off = y * stride + x * 4;
        [px[off], px[off + 1], px[off + 2], px[off + 3]]
    };

    // Bounds in device pixels: x=[16, 112), y=[12, 108).
    // Top-left (17, 13) is outside the 40px-radius squircle corner -> black.
    let tl = at(17, 13);
    assert!(
        tl[0] < 16 && tl[1] < 16 && tl[2] < 16,
        "TL should clip: {tl:?}"
    );

    // Top-right (110, 13) has radius 0 -> sharp red corner.
    let tr = at(110, 13);
    assert!(
        tr[0] > 220 && tr[1] < 60 && tr[2] < 60,
        "TR should stay sharp: {tr:?}"
    );

    // Bottom-right (110, 106) has radius 0 -> sharp red corner.
    let br = at(110, 106);
    assert!(
        br[0] > 220 && br[1] < 60 && br[2] < 60,
        "BR should stay sharp: {br:?}"
    );

    // Invalid corner radius / curvature must fail encoder validation cleanly.
    let mut bad = Encoder::new().expect("encoder");
    bad.save_layer_rrect((0.0, 0.0, 32.0, 32.0), 1.0, -4.0, 0.0);
    assert!(bad.finish().is_err(), "negative corner radius must fail");

    let mut bad_curv = Encoder::new().expect("encoder");
    bad_curv.save_layer_rrect((0.0, 0.0, 32.0, 32.0), 1.0, 8.0, 1.5);
    assert!(bad_curv.finish().is_err(), "curvature > 1 must fail");
}

#[test]
fn clipped_ellipse_keeps_independent_radii_during_replay() {
    let mut enc = Encoder::new().unwrap();
    {
        let arena = Arena::with_capacity(8192).unwrap();
        let path = Path::new(&arena).unwrap();
        path.add_ellipse(16., 16., 12., 6.)
            .add_ellipse(2., 2., -1., 3.);
        assert_eq!(path.dropped_count(), 0);
        enc.clip_rect((0., 0., 32., 16.));
        enc.fill_path(
            &path,
            FillRule::NonZero,
            &Brush::solid(rgba(255, 0, 0, 255)),
        );
    }
    let list = enc.finish().unwrap();
    let mut canvas = Canvas::new_cpu(32, 32, 1.).unwrap();
    let pass = canvas
        .begin_session(
            (),
            CanvasPassOptions {
                clear: Some(rgba(0, 0, 0, 255)),
                ..Default::default()
            },
        )
        .unwrap();
    pass.submit_display_list(&list).unwrap();
    pass.end().unwrap();
    let (_, _, stride, pixels) = canvas.read_pixels().unwrap();
    let red = |x: usize, y: usize| pixels[y * stride as usize + x * 4];
    assert_eq!(red(7, 14), 255);
    assert_eq!(red(16, 11), 255);
    assert_eq!(red(16, 8), 0);
    assert_eq!(red(16, 18), 0);
    assert_eq!(red(2, 2), 0);
}
