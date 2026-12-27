use super::*;

fn shadow(radius: f32) -> EntityShadow {
    EntityShadow {
        feet: [10.5, 64.0, -3.5],
        radius,
    }
}

/// A disc reaches one radius each way and sits a fraction of a radius above the feet.
#[test]
fn bounds_cover_one_radius_each_way_and_the_lift() {
    let caster = shadow(0.6);
    let (min, max) = caster.bounds();
    assert_eq!(min, [10.5 - 0.6, 64.0, -3.5 - 0.6]);
    assert_eq!([max[0], max[2]], [10.5 + 0.6, -3.5 + 0.6]);
    assert!((max[1] - (64.0 + SHADOW_LIFT * 0.6)).abs() < 1.0e-6);
}

/// The disc is one square in radius-1 space: two flat triangles covering the unit square.
#[test]
fn quad_mesh_is_two_flat_triangles_over_the_unit_square() {
    let mesh = shadow_quad_mesh();
    assert_eq!(mesh.len(), SHADOW_QUAD_VERTICES);
    assert_eq!(SHADOW_QUAD_VERTICES % 3, 0);
    for corner in mesh {
        assert_eq!(corner[1], 0.0, "the disc lies flat until the shader lifts it");
        assert_eq!([corner[0].abs(), corner[2].abs()], [1.0, 1.0]);
    }
    let area = |triangle: &[[f32; 3]]| {
        (triangle[1][0] - triangle[0][0]) * (triangle[2][2] - triangle[0][2])
            - (triangle[2][0] - triangle[0][0]) * (triangle[1][2] - triangle[0][2])
    };
    let areas: Vec<f32> = mesh.chunks(3).map(area).collect();
    assert_eq!(areas.len(), 2);
    for triangle in areas {
        // Twice the signed area of each half of the unit square.
        assert!(
            (triangle.abs() - 4.0).abs() < 1.0e-6,
            "each triangle covers half the square"
        );
    }
}

#[test]
fn neutral_sky_gives_the_plain_grey() {
    assert_eq!(
        entity_shadow_colour([0.5; 3], [0.0; 4]),
        [0.7, 0.7, 0.7, 1.0]
    );
}

/// The largest deviation from luminance maps to exactly 0.03 and the others scale with it.
#[test]
fn sky_hue_tints_the_grey_by_at_most_three_hundredths() {
    let sky = [0.47, 0.65, 1.0];
    let [r, g, b, a] = entity_shadow_colour(sky, [0.0; 4]);
    assert_eq!(a, 1.0);
    let tint = sky.map(|value| value * 0.5 + 0.4);
    let luminance = 0.2126 * tint[0] + 0.7152 * tint[1] + 0.0722 * tint[2];
    let largest = tint
        .map(|value| (value - luminance).abs())
        .into_iter()
        .fold(0.0, f32::max);
    assert!((b - 0.7 - 0.03 * (tint[2] - luminance) / largest).abs() < 1.0e-6);
    assert!((b - 0.73).abs() < 1.0e-6 || (r - 0.67).abs() < 1.0e-6);
    for channel in [r, g, b] {
        assert!((0.67 - 1.0e-6..=0.73 + 1.0e-6).contains(&channel));
    }
}

#[test]
fn opaque_sunrise_replaces_the_sky_tint() {
    let warm = entity_shadow_colour([0.2, 0.3, 1.0], [1.0, 0.6, 0.2, 1.0]);
    let same = entity_shadow_colour([1.2, 0.4, -0.4], [0.0; 4]);
    assert!(warm.iter().zip(same).all(|(a, b)| (a - b).abs() < 1.0e-5));
    assert!(warm[0] > 0.7 && warm[2] < 0.7);
}

#[test]
fn screen_rect_bounds_visible_volumes_and_covers_the_viewport_at_the_camera() {
    let clip_from_view =
        glam::camera::rh::proj::directx::perspective_infinite_reverse(1.2, 1.0, 0.05);
    let view_from_world = glam::camera::rh::view::look_at_mat4(
        glam::Vec3::new(0.0, 70.0, 10.0),
        glam::Vec3::new(0.0, 64.0, 0.0),
        glam::Vec3::Y,
    );
    let clip_from_world = clip_from_view * view_from_world;
    let viewport = [0, 0, 640, 640];
    let centre = EntityShadow {
        feet: [0.0, 64.0, 0.0],
        radius: 0.5,
    };
    let rect = shadow_screen_rect(clip_from_world, &[centre], viewport).unwrap();
    assert!(rect[0] < 320 && rect[2] > 320 && rect[1] < 320 && rect[3] > 320);
    assert!(rect[2] - rect[0] < 200);
    let behind = EntityShadow {
        feet: [0.0, 64.0, 40.0],
        radius: 0.5,
    };
    assert_eq!(
        shadow_screen_rect(clip_from_world, &[behind], viewport),
        None
    );
    let at_camera = EntityShadow {
        feet: [0.0, 70.5, 10.0],
        radius: 0.6,
    };
    assert_eq!(
        shadow_screen_rect(clip_from_world, &[at_camera], viewport),
        Some([0, 0, 640, 640])
    );
    assert_eq!(shadow_screen_rect(clip_from_world, &[], viewport), None);
}

#[test]
fn frame_revision_moves_only_when_the_casters_change() {
    let mut frame = EntityShadowFrame::default();
    assert!(!frame.publish(&[]));
    assert_eq!(frame.revision, 0);
    let casters = [shadow(0.6), shadow(0.3)];
    assert!(frame.publish(&casters));
    let published = Arc::clone(&frame.shadows);
    assert!(!frame.publish(&casters));
    assert_eq!(frame.revision, 1);
    assert!(Arc::ptr_eq(&published, &frame.shadows));
    assert!(frame.publish(&casters[..1]));
    assert_eq!(frame.revision, 2);
}
