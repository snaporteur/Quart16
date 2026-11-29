//! What is under the mouse.

use glam::{Mat4, Vec2, Vec3};

use super::mesh::Tri;

#[derive(Debug, Clone, Copy)]
pub struct Ray {
    pub from: Vec3,
    pub dir: Vec3,
}

impl Ray {
    /// The ray through a point of a perspective view (points from its top left corner).
    pub fn through(matrix: Mat4, size: Vec2, p: Vec2) -> Self {
        let inv = matrix.inverse();
        let ndc = Vec2::new(p.x / size.x * 2.0 - 1.0, 1.0 - p.y / size.y * 2.0);
        let (a, b) = (inv.project_point3(ndc.extend(0.0)), inv.project_point3(ndc.extend(0.9)));
        Self { from: a, dir: (b - a).normalize_or_zero() }
    }

    /// The ray seen from something placed by `m`: distances along it stay the same.
    pub fn local(&self, m: Mat4) -> Self {
        let inv = m.inverse();
        let (from, dir) = (inv.transform_point3(self.from), inv.transform_vector3(self.dir));
        Self { from, dir }
    }

    /// Distance to the front of a triangle.
    pub fn triangle(&self, t: &Tri) -> Option<f32> {
        let (e1, e2) = (t.p[1] - t.p[0], t.p[2] - t.p[0]);
        let h = self.dir.cross(e2);
        let det = e1.dot(h);
        if det < 1e-9 {
            return None;
        }
        let s = self.from - t.p[0];
        let u = s.dot(h) / det;
        let q = s.cross(e1);
        let v = self.dir.dot(q) / det;
        let d = e2.dot(q) / det;
        (u >= 0.0 && v >= 0.0 && u + v <= 1.0 && d > 0.0).then_some(d)
    }

    pub fn triangles(&self, list: &[Tri]) -> Option<f32> {
        list.iter().filter_map(|t| self.triangle(t)).reduce(f32::min)
    }

    /// Distance to a box; 0 from the inside.
    pub fn aabb(&self, min: Vec3, max: Vec3) -> Option<f32> {
        let (a, b) = ((min - self.from) / self.dir, (max - self.from) / self.dir);
        // A direction parallel to a side gives infinities, or NaN on the side itself.
        let lo = a.min(b).to_array().into_iter().filter(|v| !v.is_nan()).fold(0.0, f32::max);
        let hi = a.max(b).to_array().into_iter().filter(|v| !v.is_nan()).fold(f32::MAX, f32::min);
        (lo <= hi).then_some(lo)
    }

    pub fn at(&self, d: f32) -> Vec3 {
        self.from + self.dir * d
    }
}

/// The box around the eight corners of a box placed by `m`.
pub fn bounds(m: Mat4, min: Vec3, max: Vec3) -> (Vec3, Vec3) {
    let corner = |i: usize| {
        let pick = |bit: usize, a: f32, b: f32| if i & bit == 0 { a } else { b };
        m.transform_point3(Vec3::new(
            pick(1, min.x, max.x),
            pick(2, min.y, max.y),
            pick(4, min.z, max.z),
        ))
    };
    (1..8).fold((corner(0), corner(0)), |(lo, hi), i| (lo.min(corner(i)), hi.max(corner(i))))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::geom::camera::Free;

    const SIZE: Vec2 = Vec2::new(800.0, 600.0);

    #[test]
    fn a_ray_goes_where_the_point_is_drawn() {
        let c = Free {
            pos: Vec3::new(5.0, 2.0, 9.0),
            yaw: 0.7,
            pitch: -0.2,
            fov: crate::geom::camera::FOV_Y,
        };
        let target = c.pos + c.forward() * 12.0 + c.right() * 3.0 + Vec3::Y;
        let ndc = c.matrix(SIZE).project_point3(target);
        let p = Vec2::new(ndc.x + 1.0, 1.0 - ndc.y) * 0.5 * SIZE;
        let r = Ray::through(c.matrix(SIZE), SIZE, p);
        assert!((target - r.from).normalize().dot(r.dir) > 0.99999);
    }

    #[test]
    fn only_the_front_of_a_triangle_is_hit() {
        let p = [Vec3::ZERO, Vec3::Z, Vec3::X];
        let t = Tri { p, uv: [Vec2::ZERO; 3], material: 0 };
        let down = Ray { from: Vec3::new(0.2, 5.0, 0.2), dir: Vec3::NEG_Y };
        assert_eq!(down.triangle(&t), Some(5.0));
        let up = Ray { from: Vec3::new(0.2, -5.0, 0.2), dir: Vec3::Y };
        assert_eq!(up.triangle(&t), None);
        let aside = Ray { from: Vec3::new(0.8, 5.0, 0.8), dir: Vec3::NEG_Y };
        assert_eq!(aside.triangle(&t), None);
        let m = Mat4::from_translation(Vec3::new(10.0, 1.0, 0.0));
        let r = Ray { from: Vec3::new(10.2, 5.0, 0.2), dir: Vec3::NEG_Y };
        assert_eq!(r.local(m).triangle(&t), Some(4.0));
    }

    #[test]
    fn boxes_are_hit_from_outside_and_inside() {
        let (a, b) = (Vec3::ZERO, Vec3::ONE);
        let r = |from, dir| Ray { from, dir };
        assert_eq!(r(Vec3::new(0.5, 0.5, 5.0), Vec3::NEG_Z).aabb(a, b), Some(4.0));
        assert_eq!(r(Vec3::splat(0.5), Vec3::X).aabb(a, b), Some(0.0));
        assert_eq!(r(Vec3::new(2.0, 0.5, 5.0), Vec3::NEG_Z).aabb(a, b), None);
        assert_eq!(r(Vec3::new(0.5, 0.5, 5.0), Vec3::Z).aabb(a, b), None);
        let m = Mat4::from_rotation_y(std::f32::consts::FRAC_PI_2);
        let (lo, hi) = bounds(m, Vec3::ZERO, Vec3::new(2.0, 1.0, 1.0));
        assert!((hi - lo - Vec3::new(1.0, 1.0, 2.0)).length() < 1e-4);
    }
}
