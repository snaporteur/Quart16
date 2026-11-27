/*
 * test_camera.c - camera placement, view basis, projection and frustum tests
 * (task T7).
 */
#include "e_test.h"
#include "e_camera.h"

#include <math.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)

static const double PI = 3.14159265358979323846;

/* Reference focal length: (W / 2) / tan(30 degrees). */
static double ref_focal(void)
{
    return (E_SCREEN_W / 2.0) / tan(PI / 6.0);
}

static e_camera make_cam(double x, double y, double z, double yaw_deg, double pitch_deg)
{
    e_camera c;
    c.pos = e_v3(FX(x), FX(y), FX(z));
    c.yaw = (e_angle)(int32_t)floor(yaw_deg * 65536.0 / 360.0 + 0.5);
    c.pitch = (e_angle)(uint16_t)(int16_t)floor(pitch_deg * 65536.0 / 360.0 + 0.5);
    return c;
}

/* Reference projection with doubles, same conventions as e_camera.h. */
static void ref_project(const e_camera *c, double px, double py, double pz, double *sx,
                        double *sy, double *depth)
{
    double yaw = c->yaw * 2.0 * PI / 65536.0;
    double pitch = (int16_t)c->pitch * 2.0 * PI / 65536.0;
    double right[3], up[3], fwd[3], d[3], X, Y, Z, f = ref_focal();
    right[0] = cos(yaw); right[1] = 0; right[2] = -sin(yaw);
    up[0] = sin(yaw) * sin(pitch); up[1] = cos(pitch); up[2] = cos(yaw) * sin(pitch);
    fwd[0] = -sin(yaw) * cos(pitch); fwd[1] = sin(pitch); fwd[2] = -cos(yaw) * cos(pitch);
    d[0] = px - TO_D(c->pos.x);
    d[1] = py - TO_D(c->pos.y);
    d[2] = pz - TO_D(c->pos.z);
    X = d[0] * right[0] + d[1] * right[1] + d[2] * right[2];
    Y = d[0] * up[0] + d[1] * up[1] + d[2] * up[2];
    Z = d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2];
    *sx = E_SCREEN_W / 2.0 + f * X / Z;
    *sy = E_SCREEN_H / 2.0 - f * Y / Z;
    *depth = Z;
}

E_TEST(view_basis_yaw_zero_looks_north)
{
    e_camera c = make_cam(0, 0, 0, 0, 0);
    e_view v;
    e_view_setup(&v, &c);
    E_CHECK_EQ_INT(v.fwd.x, 0);
    E_CHECK_EQ_INT(v.fwd.z, -E_FX_ONE);
    E_CHECK_EQ_INT(v.right.x, E_FX_ONE);
    E_CHECK_EQ_INT(v.right.y, 0);
    E_CHECK_EQ_INT(v.up.y, E_FX_ONE);
    E_CHECK_NEAR(TO_D(v.focal), ref_focal(), 0.05); /* sin/cos LUT: 1e-4 */
    E_CHECK_EQ_INT(v.cx, E_FX(160));
    E_CHECK_EQ_INT(v.cy, E_FX(111));
}

E_TEST(view_basis_yaw_90_looks_west)
{
    e_camera c = make_cam(0, 0, 0, 90, 0);
    e_view v;
    e_view_setup(&v, &c);
    E_CHECK_NEAR(TO_D(v.fwd.x), -1.0, 1e-4);
    E_CHECK_NEAR(TO_D(v.fwd.z), 0.0, 1e-4);
    /* Looking west, the right hand points north (-Z). */
    E_CHECK_NEAR(TO_D(v.right.z), -1.0, 1e-4);
    /* e_yaw_forward agrees with the view. */
    E_CHECK_NEAR(TO_D(e_yaw_forward(c.yaw).x), -1.0, 1e-4);
}

E_TEST(project_known_points)
{
    e_camera c = make_cam(3, 2, 5, 0, 0);
    e_view v;
    e_rvert o;
    e_view_setup(&v, &c);

    /* Straight ahead: the screen centre, invz = K / 10. */
    E_REQUIRE(e_view_project(&v, e_view_from_world(&v, e_v3(FX(3), FX(2), FX(-5))), &o));
    E_CHECK_NEAR(o.x / 16.0, 160.0, 0.07);
    E_CHECK_NEAR(o.y / 16.0, 111.0, 0.07);
    E_CHECK_NEAR(o.invz, E_INVZ_K / 10.0, 1.0);

    /* On the right edge of the field of view: x = W. */
    E_REQUIRE(e_view_project(&v, e_view_from_world(&v, e_v3(FX(3 + 10 * tan(PI / 6)), FX(2),
                                                          FX(-5))), &o));
    E_CHECK_NEAR(o.x / 16.0, 320.0, 0.1);

    /* 1 m above the axis, 10 m away: y = cy - focal / 10. */
    E_REQUIRE(e_view_project(&v, e_view_from_world(&v, e_v3(FX(3), FX(3), FX(-5))), &o));
    E_CHECK_NEAR(o.y / 16.0, 111.0 - ref_focal() / 10.0, 0.1);

    /* Behind the near plane: refused. */
    E_CHECK(!e_view_project(&v, e_view_from_world(&v, e_v3(FX(3), FX(2), FX(4.9))), &o));
    /* At the near plane: the largest depth value. */
    E_REQUIRE(e_view_project(&v, e_v3(0, 0, E_NEAR), &o));
    E_CHECK(o.invz >= 65500);
}

E_TEST(project_matches_reference_for_rotated_cameras)
{
    static const double cams[][5] = {
        { 31, 3, 18, 180, -18 }, { 10, 1.7, 40, 37, -5 }, { 50, 12, 50, 225, -40 },
        { 0.5, 0.4, 0.5, -100, 25 },
    };
    unsigned k;
    int i;
    for (k = 0; k < E_ARRAY_COUNT(cams); k++) {
        e_camera c = make_cam(cams[k][0], cams[k][1], cams[k][2], cams[k][3], cams[k][4]);
        e_view v;
        e_view_setup(&v, &c);
        for (i = 0; i < 50; i++) {
            /* Points in front of the camera at 1-30 m. */
            double t = 1.0 + i * 0.6, a = i * 0.37, b = i * 0.11 - 2.5;
            double px = cams[k][0] + t * -sin(cams[k][3] * PI / 180) + a * cos(i * 1.3);
            double py = cams[k][1] + b;
            double pz = cams[k][2] + t * -cos(cams[k][3] * PI / 180) + a * sin(i * 1.3);
            double sx, sy, z;
            e_rvert o;
            ref_project(&c, px, py, pz, &sx, &sy, &z);
            if (z < 0.3 || fabs(sx - 160) > 1000 || fabs(sy - 111) > 1000) continue;
            E_REQUIRE(e_view_project(&v, e_view_from_world(&v, e_v3(FX(px), FX(py), FX(pz))), &o));
            E_CHECK_NEAR(o.x / 16.0, sx, 0.15 + fabs(sx - 160) * 1e-3);
            E_CHECK_NEAR(o.y / 16.0, sy, 0.15 + fabs(sy - 111) * 1e-3);
            E_CHECK_NEAR(o.invz, E_INVZ_K / z, 1.0 + E_INVZ_K / z * 1e-3);
        }
    }
}

E_TEST(look_at_and_follow)
{
    e_camera c = make_cam(0, 0, 0, 0, 0);
    e_view v;
    e_rvert o;

    /* Looking at a point puts it at the screen centre. */
    c.pos = e_v3(FX(4), FX(5), FX(6));
    e_camera_look_at(&c, e_v3(FX(-3), FX(1), FX(20)));
    e_view_setup(&v, &c);
    E_REQUIRE(e_view_project(&v, e_view_from_world(&v, e_v3(FX(-3), FX(1), FX(20))), &o));
    E_CHECK_NEAR(o.x / 16.0, 160.0, 0.3);
    E_CHECK_NEAR(o.y / 16.0, 111.0, 0.3);
    E_CHECK((int16_t)c.pitch < 0); /* looking down */

    /* Follow: 6 m behind a heading of 180 degrees (south) and 2 m up. */
    e_camera_follow(&c, e_v3(FX(31), FX(1), FX(24)), E_ANGLE_HALF, E_FX(6), E_FX(2));
    E_CHECK_NEAR(TO_D(c.pos.x), 31.0, 1e-3);
    E_CHECK_NEAR(TO_D(c.pos.y), 3.0, 1e-3);
    E_CHECK_NEAR(TO_D(c.pos.z), 18.0, 1e-3);
    E_CHECK_NEAR(c.yaw, 32768, 2);
    E_CHECK_NEAR((int16_t)c.pitch * 360.0 / 65536.0, -atan(2.0 / 6.0) * 180 / PI, 0.05);

    /* Straight down: pitch is clamped. */
    c.pos = e_v3(0, FX(10), 0);
    e_camera_look_at(&c, e_v3(0, 0, 0));
    E_CHECK_EQ_INT((int16_t)c.pitch, -(int16_t)E_CAMERA_PITCH_MAX);
    E_CHECK_EQ_INT(e_camera_clamp_pitch(E_ANGLE_DEG(89)), E_CAMERA_PITCH_MAX);
}

E_TEST(frustum_spheres)
{
    e_camera c = make_cam(0, 0, 0, 0, 0); /* at the origin, looking at -Z */
    e_view v;
    e_view_setup(&v, &c);
    E_CHECK(e_view_sphere_visible(&v, e_v3(0, 0, FX(-10)), FX(1)));
    E_CHECK(!e_view_sphere_visible(&v, e_v3(0, 0, FX(10)), FX(1)));     /* behind */
    E_CHECK(e_view_sphere_visible(&v, e_v3(0, 0, FX(0.5)), FX(1)));     /* around the camera */
    /* The far plane is at E_DRAW_DISTANCE (26 m). */
    E_CHECK(!e_view_sphere_visible(&v, e_v3(0, 0, FX(-40)), FX(1)));    /* beyond the far plane */
    E_CHECK(!e_view_sphere_visible(&v, e_v3(0, 0, -E_DRAW_DISTANCE - FX(1.5)), FX(1)));
    E_CHECK(e_view_sphere_visible(&v, e_v3(0, 0, -E_DRAW_DISTANCE - FX(0.5)), FX(1))); /* crossing it */
    /* Left of the 30 degree half-angle at 10 m: tan(30) * 10 = 5.77. */
    E_CHECK(!e_view_sphere_visible(&v, e_v3(FX(-8), 0, FX(-10)), FX(1)));
    E_CHECK(e_view_sphere_visible(&v, e_v3(FX(-6.5), 0, FX(-10)), FX(1)));
    E_CHECK(!e_view_sphere_visible(&v, e_v3(FX(8), 0, FX(-10)), FX(1)));
    /* Vertical half-extent at 10 m: 111 / focal * 10 = 4.0 m. */
    E_CHECK(!e_view_sphere_visible(&v, e_v3(0, FX(6), FX(-10)), FX(1)));
    E_CHECK(e_view_sphere_visible(&v, e_v3(0, FX(4.5), FX(-10)), FX(1)));
    E_CHECK(!e_view_sphere_visible(&v, e_v3(0, FX(-6), FX(-10)), FX(1)));
}

E_TEST(frustum_boxes)
{
    e_camera c = make_cam(10, 2, 10, 90, -10); /* looking west, a bit down */
    e_view v;
    e_view_setup(&v, &c);
    /* In front (west). */
    E_CHECK(e_view_box_visible(&v, e_v3(FX(0), 0, FX(8)), e_v3(FX(2), FX(3), FX(12))));
    /* Behind (east). */
    E_CHECK(!e_view_box_visible(&v, e_v3(FX(14), 0, FX(8)), e_v3(FX(20), FX(3), FX(12))));
    /* A big box around the camera. */
    E_CHECK(e_view_box_visible(&v, e_v3(FX(-10), 0, FX(-10)), e_v3(FX(30), FX(3), FX(30))));
    /* Far beyond the draw distance. */
    E_CHECK(!e_view_box_visible(&v, e_v3(FX(-40), 0, FX(8)), e_v3(FX(-30), FX(3), FX(12))));
    /* Off to the side (north, at the same distance as it is far). */
    E_CHECK(!e_view_box_visible(&v, e_v3(FX(4), 0, FX(-10)), e_v3(FX(5), FX(1), FX(-9))));
    /* A flat floor box under the camera's view. */
    E_CHECK(e_view_box_visible(&v, e_v3(FX(-2), 0, FX(6)), e_v3(FX(8), 0, FX(14))));
}
