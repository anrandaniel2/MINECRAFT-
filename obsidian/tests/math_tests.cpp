#include "obsidian/math/geom.hpp"
#include "obsidian/math/mat.hpp"
#include "obsidian/math/vec.hpp"
#include "test_harness.hpp"

using namespace obsidian::math;

OBS_TEST(vec_arithmetic_and_normalization) {
    const Vec3 a{3.0f, 4.0f, 0.0f};
    CHECK_NEAR(length(a), 5.0, 1e-6);
    const Vec3 unit = normalize(a);
    CHECK_NEAR(length(unit), 1.0, 1e-6);
    CHECK_NEAR(dot(unit, Vec3{1.0f, 0.0f, 0.0f}), 0.6, 1e-6);
    CHECK_EQ(cross(Vec3{1.0f, 0.0f, 0.0f}, Vec3{0.0f, 1.0f, 0.0f}), (Vec3{0.0f, 0.0f, 1.0f}));
}

OBS_TEST(floor_division_matches_bedrock_chunk_math) {
    CHECK_EQ(floor_div(-1, 16), -1);
    CHECK_EQ(floor_div(-16, 16), -1);
    CHECK_EQ(floor_div(-17, 16), -2);
    CHECK_EQ(floor_div(15, 16), 0);
    CHECK_EQ(floor_mod(-1, 16), 15);
    const Vec3i section = Vec3i{-1, 40, -17}.floored_div(16);
    CHECK_EQ(section, (Vec3i{-1, 2, -2}));
}

OBS_TEST(projection_places_near_and_far_planes) {
    const Mat4 projection = Mat4::perspective(70.0f, 16.0f / 9.0f, 0.05f, 512.0f);
    const Vec4 near_point = projection * Vec4{0.0f, 0.0f, -0.05f, 1.0f};
    CHECK_NEAR(near_point.z / near_point.w, 0.0, 1e-5);
    const Vec4 far_point = projection * Vec4{0.0f, 0.0f, -512.0f, 1.0f};
    CHECK_NEAR(far_point.z / far_point.w, 1.0, 1e-4);
}

OBS_TEST(reversed_z_projection_puts_near_at_one) {
    const Mat4 projection = Mat4::perspective_reversed_z(70.0f, 1.0f, 0.05f);
    const Vec4 near_point = projection * Vec4{0.0f, 0.0f, -0.05f, 1.0f};
    CHECK_NEAR(near_point.z / near_point.w, 1.0, 1e-5);
    const Vec4 far_point = projection * Vec4{0.0f, 0.0f, -100000.0f, 1.0f};
    CHECK_NEAR(far_point.z / far_point.w, 0.0, 1e-4);
}

OBS_TEST(matrix_inverse_round_trips_a_trs) {
    const Mat4 model = compose_trs(Vec3{12.0f, 64.0f, -3.5f}, Vec3{0.0f, 33.0f, 0.0f},
                                   Vec3{1.0f, 2.0f, 1.0f});
    const Mat4 inverse = model.inverse();
    const Vec3 point{1.0f, 2.0f, 3.0f};
    const Vec3 round_trip = inverse.transform_point(model.transform_point(point));
    CHECK_NEAR(round_trip.x, point.x, 1e-4);
    CHECK_NEAR(round_trip.y, point.y, 1e-4);
    CHECK_NEAR(round_trip.z, point.z, 1e-4);
}

OBS_TEST(frustum_rejects_boxes_behind_the_camera) {
    const Mat4 view = Mat4::look_at(Vec3{0.0f, 0.0f, 0.0f}, Vec3{0.0f, 0.0f, -1.0f},
                                    Vec3{0.0f, 1.0f, 0.0f});
    const Mat4 projection = Mat4::perspective(70.0f, 1.0f, 0.05f, 256.0f);
    const Frustum frustum = Frustum::from_view_projection(projection * view);
    CHECK(frustum.intersects(Aabb{Vec3{-1.0f, -1.0f, -10.0f}, Vec3{1.0f, 1.0f, -8.0f}}));
    CHECK(!frustum.intersects(Aabb{Vec3{-1.0f, -1.0f, 8.0f}, Vec3{1.0f, 1.0f, 10.0f}}));
    CHECK(!frustum.intersects(Aabb{Vec3{40.0f, -1.0f, -10.0f}, Vec3{42.0f, 1.0f, -8.0f}}));
    CHECK(frustum.contains(Vec3{0.0f, 0.0f, -5.0f}));
}

OBS_TEST(ray_box_intersection_reports_entry_distance) {
    Ray ray;
    ray.origin = Vec3{0.5f, 0.5f, 0.5f};
    ray.direction = Vec3{0.0f, 0.0f, 1.0f};
    ray.max_distance = 10.0f;
    float entry = 0.0f;
    CHECK(ray_intersects(ray, Aabb{Vec3{0.0f, 0.0f, 2.0f}, Vec3{1.0f, 1.0f, 3.0f}}, entry));
    CHECK_NEAR(entry, 1.5, 1e-5);

    Ray away;
    away.origin = Vec3{0.5f, 0.5f, 0.5f};
    away.direction = Vec3{0.0f, 0.0f, -1.0f};
    CHECK(!ray_intersects(away, Aabb{Vec3{0.0f, 0.0f, 2.0f}, Vec3{1.0f, 1.0f, 3.0f}}, entry));
}

OBS_TEST(sweep_reports_the_blocking_axis) {
    const Aabb player{Vec3{0.0f, 1.0f, 0.0f}, Vec3{0.6f, 2.8f, 0.6f}};
    const Aabb floor{Vec3{-4.0f, -1.0f, -4.0f}, Vec3{4.0f, 0.0f, 4.0f}};
    const SweepResult result = sweep_aabb(player, Vec3{0.0f, -2.0f, 0.0f}, floor);
    CHECK(result.hit);
    CHECK_NEAR(result.time, 0.5, 1e-4);
    CHECK_EQ(result.axis, (Vec3{0.0f, 1.0f, 0.0f}));
}

OBS_TEST(sweep_misses_when_the_path_is_clear) {
    const Aabb player{Vec3{0.0f, 0.0f, 0.0f}, Vec3{0.6f, 1.8f, 0.6f}};
    const Aabb wall{Vec3{5.0f, 0.0f, -4.0f}, Vec3{6.0f, 3.0f, 4.0f}};
    const SweepResult result = sweep_aabb(player, Vec3{1.0f, 0.0f, 0.0f}, wall);
    CHECK(!result.hit);
}

OBS_TEST(camera_direction_uses_bedrock_angles) {
    // Yaw 0 looks towards +Z in Bedrock's coordinate convention.
    const Vec3 forward = direction_from_angles(0.0f, 0.0f);
    CHECK_NEAR(forward.z, 1.0, 1e-6);
    CHECK_NEAR(forward.x, 0.0, 1e-6);
    const Vec3 right_turn = direction_from_angles(90.0f, 0.0f);
    CHECK_NEAR(right_turn.x, -1.0, 1e-6);
    const Vec3 up = direction_from_angles(0.0f, -90.0f);
    CHECK_NEAR(up.y, 1.0, 1e-6);
}
