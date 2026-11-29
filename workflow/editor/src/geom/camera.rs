//! The cameras of the views. World axes: X east, Y up, Z south, right-handed.

use std::f32::consts::FRAC_PI_2;

use glam::{Mat4, Vec2, Vec3, Vec4};

/// Vertical field of view of the free camera, radians.
pub const FOV_Y: f32 = 1.05;
/// The one of the game: 60 degrees across 320 pixels (`E_FOV`), on 222 lines.
pub const GAME_FOV_Y: f32 = 0.7618;
const NEAR: f32 = 0.05;
const FAR: f32 = 2000.0;
/// Limits of the zoom of the 2D views, in points per metre.
const ZOOM: (f32, f32) = (0.5, 2000.0);

/// What a view shows.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    Camera,
    Top,
    Left,
    Right,
    Front,
}

impl Kind {
    pub const ALL: [Kind; 5] = [Kind::Camera, Kind::Top, Kind::Left, Kind::Right, Kind::Front];

    pub fn label(self) -> &'static str {
        match self {
            Kind::Camera => "camera",
            Kind::Top => "top (x/z)",
            Kind::Left => "left (z/y)",
            Kind::Right => "right (z/y)",
            Kind::Front => "front (x/y)",
        }
    }

    /// The world directions of the right and of the top of a 2D view. `Left` looks east and
    /// `Right` looks west, so they mirror each other; `Front` has X to the right like `Top`.
    pub fn axes(self) -> (Vec3, Vec3) {
        match self {
            Kind::Camera | Kind::Top => (Vec3::X, Vec3::NEG_Z),
            Kind::Left => (Vec3::Z, Vec3::Y),
            Kind::Right => (Vec3::NEG_Z, Vec3::Y),
            Kind::Front => (Vec3::X, Vec3::Y),
        }
    }
}

/// The free camera.
#[derive(Debug, Clone, Copy)]
pub struct Free {
    pub pos: Vec3,
    /// Radians, counter-clockwise seen from above, 0 = north (-Z), like the engine.
    pub yaw: f32,
    /// Radians, positive upwards.
    pub pitch: f32,
    /// Vertical field of view, radians.
    pub fov: f32,
}

impl Free {
    /// A camera that looks at a point.
    pub fn looking(pos: Vec3, target: Vec3, fov: f32) -> Self {
        let d = target - pos;
        let yaw = (-d.x).atan2(-d.z);
        let pitch = d.y.atan2(Vec2::new(d.x, d.z).length());
        Self { pos, yaw, pitch, fov }
    }

    pub fn forward(&self) -> Vec3 {
        let (sy, cy) = self.yaw.sin_cos();
        let (sp, cp) = self.pitch.sin_cos();
        Vec3::new(-sy * cp, sp, -cy * cp)
    }

    pub fn right(&self) -> Vec3 {
        let (s, c) = self.yaw.sin_cos();
        Vec3::new(c, 0.0, -s)
    }

    /// Turns by a mouse movement in points.
    pub fn look(&mut self, delta: Vec2) {
        const SPEED: f32 = 0.005;
        self.yaw = (self.yaw - delta.x * SPEED).rem_euclid(std::f32::consts::TAU);
        let limit = FRAC_PI_2 - 0.01;
        self.pitch = (self.pitch - delta.y * SPEED).clamp(-limit, limit);
    }

    /// Moves along its own axes: `x` right, `y` up (the world's), `z` forward, in metres.
    pub fn fly(&mut self, d: Vec3) {
        self.pos += self.right() * d.x + Vec3::Y * d.y + self.forward() * d.z;
    }

    pub fn matrix(&self, size: Vec2) -> Mat4 {
        Mat4::perspective_rh(self.fov, size.x / size.y, NEAR, FAR)
            * Mat4::look_to_rh(self.pos, self.forward(), Vec3::Y)
    }
}

/// The camera of a 2D view.
#[derive(Debug, Clone, Copy)]
pub struct Ortho {
    /// The world point at the centre of the view.
    pub center: Vec3,
    /// Points per metre.
    pub zoom: f32,
}

impl Ortho {
    /// The position in the plane of the view (right, up), in metres, of a point of the view
    /// (points from its top left corner).
    pub fn plane_at(&self, kind: Kind, size: Vec2, p: Vec2) -> Vec2 {
        let (u, v) = kind.axes();
        let d = (p - size * 0.5) / self.zoom;
        Vec2::new(self.center.dot(u) + d.x, self.center.dot(v) - d.y)
    }

    /// Moves the view with a mouse drag, in points.
    pub fn pan(&mut self, kind: Kind, delta: Vec2) {
        let (u, v) = kind.axes();
        self.center += (v * delta.y - u * delta.x) / self.zoom;
    }

    /// Zooms by a factor, keeping the world point under `p` in place.
    pub fn zoom_at(&mut self, kind: Kind, size: Vec2, p: Vec2, factor: f32) {
        let before = self.plane_at(kind, size, p);
        self.zoom = (self.zoom * factor).clamp(ZOOM.0, ZOOM.1);
        let d = before - self.plane_at(kind, size, p);
        let (u, v) = kind.axes();
        self.center += u * d.x + v * d.y;
    }

    /// Everything lands at the same depth: 2D views are drawn in order, without a depth test.
    pub fn matrix(&self, kind: Kind, size: Vec2) -> Mat4 {
        let (u, v) = kind.axes();
        let s = Vec2::splat(2.0 * self.zoom) / size;
        Mat4::from_cols(
            Vec4::new(u.x * s.x, v.x * s.y, 0.0, 0.0),
            Vec4::new(u.y * s.x, v.y * s.y, 0.0, 0.0),
            Vec4::new(u.z * s.x, v.z * s.y, 0.0, 0.0),
            Vec4::new(-self.center.dot(u) * s.x, -self.center.dot(v) * s.y, 0.5, 1.0),
        )
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const SIZE: Vec2 = Vec2::new(800.0, 600.0);

    fn close(a: Vec3, b: Vec3) {
        assert!((a - b).length() < 1e-3, "{a} != {b}");
    }

    #[test]
    fn the_free_camera_turns_like_the_engine() {
        let mut c = Free { pos: Vec3::ZERO, yaw: 0.0, pitch: 0.0, fov: FOV_Y };
        close(c.forward(), Vec3::NEG_Z);
        close(c.right(), Vec3::X);
        c.yaw = FRAC_PI_2;
        close(c.forward(), Vec3::NEG_X);
        close(c.right(), Vec3::NEG_Z);
        c.look(Vec2::new(0.0, -1e6));
        assert!(c.pitch < FRAC_PI_2 && c.matrix(SIZE).is_finite());
    }

    #[test]
    fn the_free_camera_sees_what_is_ahead_and_to_the_right() {
        let c = Free { pos: Vec3::new(5.0, 2.0, 9.0), yaw: 0.7, pitch: -0.2, fov: FOV_Y };
        let p = c.matrix(SIZE).project_point3(c.pos + c.forward() * 10.0);
        assert!(p.x.abs() < 1e-3 && p.y.abs() < 1e-3 && (0.0..1.0).contains(&p.z), "{p}");
        let q = c.matrix(SIZE).project_point3(c.pos + c.forward() * 10.0 + c.right());
        assert!(q.x > 0.0);
    }

    #[test]
    fn plane_and_matrix_agree_in_every_2d_view() {
        let o = Ortho { center: Vec3::new(3.0, 4.0, 5.0), zoom: 16.0 };
        for kind in [Kind::Top, Kind::Left, Kind::Right, Kind::Front] {
            let (u, v) = kind.axes();
            let p = Vec2::new(120.0, 450.0);
            let at = o.plane_at(kind, SIZE, p);
            let ndc = o.matrix(kind, SIZE).project_point3(u * at.x + v * at.y);
            let back = (Vec2::new(ndc.x, -ndc.y) + 1.0) * 0.5 * SIZE;
            assert!((back - p).length() < 1e-2, "{kind:?}: {back}");
        }
    }

    #[test]
    fn left_and_right_mirror_each_other() {
        let o = Ortho { center: Vec3::ZERO, zoom: 10.0 };
        let p = Vec3::new(7.0, 2.0, 3.0);
        let l = o.matrix(Kind::Left, SIZE).project_point3(p);
        let r = o.matrix(Kind::Right, SIZE).project_point3(p);
        assert!((l.x + r.x).abs() < 1e-6 && (l.y - r.y).abs() < 1e-6 && l.x > 0.0);
    }

    #[test]
    fn zooming_keeps_the_point_under_the_cursor_and_panning_follows_it() {
        for kind in [Kind::Top, Kind::Left, Kind::Right, Kind::Front] {
            let mut o = Ortho { center: Vec3::new(1.0, 2.0, 3.0), zoom: 16.0 };
            let p = Vec2::new(50.0, 70.0);
            let before = o.plane_at(kind, SIZE, p);
            o.zoom_at(kind, SIZE, p, 1.7);
            assert!((o.plane_at(kind, SIZE, p) - before).length() < 1e-3, "{kind:?}");
            let d = Vec2::new(30.0, -20.0);
            o.pan(kind, d);
            assert!((o.plane_at(kind, SIZE, p + d) - before).length() < 1e-3, "{kind:?}");
            o.zoom_at(kind, SIZE, p, 1e9);
            assert_eq!(o.zoom, ZOOM.1);
        }
    }
}
