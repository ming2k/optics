//! The safe API must reject foreign resources and leave a reusable frame slot.
#![cfg(target_os = "linux")]

use optics_gfx::{
    ColorVertex, Device, IndexedDraw, IndexedGeometry, IndexedPipeline, IndexedTexture, Surface,
};

#[test]
fn rejected_recordings_release_the_slot_and_keep_device_ownership() {
    let Ok(d) = Device::new(true, &[], &[], 1) else {
        eprintln!("skipping: no Vulkan device");
        return;
    };
    let surface = Surface::offscreen_readback(&d, 32, 32).unwrap();
    drop(d);
    let local = surface.device();
    let other = Device::new(true, &[], &[], 1).unwrap();
    let vertices =
        [[-1., -1., 0., 1.], [1., -1., 0., 1.], [0., 1., 0., 1.]].map(|position| ColorVertex {
            position,
            color: [1.; 4],
            uv: [0.5; 2],
            ..Default::default()
        });
    assert!(IndexedGeometry::new(&local, &vertices, &[0, 1, 3]).is_err());
    let foreign = IndexedGeometry::new(&other, &vertices, &[0, 1, 2]).unwrap();
    let geometry = IndexedGeometry::new(&local, &vertices, &[0, 1, 2]).unwrap();
    assert!(IndexedTexture::new(&local, 1, 1, &[0; 3]).is_err());
    assert!(IndexedTexture::new(&local, u32::MAX, 1, &[]).is_err());
    let white = IndexedTexture::new(&local, 1, 1, &[255; 4]).unwrap();
    let foreign_texture = IndexedTexture::new(&other, 1, 1, &[255; 4]).unwrap();
    let mut frame = surface.begin_frame().unwrap();
    let mut pipeline = IndexedPipeline::new(&local, frame.target_info()).unwrap();
    let draw = IndexedDraw {
        geometry: &foreign,
        texture: None,
        transform: [
            1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1.,
        ],
        tint: [0., 1., 0., 1.],
        uv_rect: [0., 0., 1., 1.],
        normal_transform: [0.; 12],
        parameters: [0.; 8],
        fragment_index: 0,
        views: optics_gfx::IndexedViews::Color,
    };
    let clear = [0., 0., 0., 1.];
    assert!(pipeline.draw(&mut frame, clear, [0.; 16], [draw]).is_err());
    assert!(
        pipeline
            .draw(
                &mut frame,
                clear,
                [0.; 16],
                [IndexedDraw {
                    geometry: &geometry,
                    texture: Some(&foreign_texture),
                    ..draw
                }]
            )
            .is_err()
    );
    for invalid in [
        IndexedDraw {
            geometry: &geometry,
            fragment_index: 1,
            ..draw
        },
        IndexedDraw {
            geometry: &geometry,
            views: optics_gfx::IndexedViews::Both,
            ..draw
        },
        IndexedDraw {
            geometry: &geometry,
            parameters: [f32::NAN; 8],
            ..draw
        },
    ] {
        assert!(
            pipeline
                .draw(&mut frame, clear, [0.; 16], [invalid])
                .is_err()
        );
    }
    drop(frame);
    let mut frame = surface.begin_frame().unwrap();
    let draw = IndexedDraw {
        geometry: &geometry,
        texture: Some(&white),
        ..draw
    };
    pipeline.draw(&mut frame, clear, [0.; 16], [draw]).unwrap();
    drop(frame);
    let mut frame = surface.begin_frame().unwrap();
    pipeline.draw(&mut frame, clear, [0.; 16], [draw]).unwrap();
    drop(pipeline);
    drop(geometry);
    drop(white);
    frame.submit().unwrap().present().unwrap();
    let mut pixels = vec![0; 32 * 32 * 4];
    surface.read_pixels(&mut pixels).unwrap();
    let center = (16 * 32 + 16) * 4;
    assert_eq!(&pixels[center..][..4], &[0, 255, 0, 255]);
}
