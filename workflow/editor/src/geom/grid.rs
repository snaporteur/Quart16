//! The grid of the editor and its lines in a 2D view.

use glam::Vec2;

/// Smallest and largest steps of the grid, metres.
const STEP: (f32, f32) = (1.0 / 16.0, 16.0);
/// Lines closer than this many points are not drawn.
const MIN_SPACING: f32 = 6.0;
/// One line out of this many is a strong one.
const MAJOR: i64 = 8;

/// The strength of a line.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub enum Weight {
    Minor,
    Major,
    /// Through the origin.
    Axis,
}

/// The next finer step.
pub fn finer(step: f32) -> f32 {
    (step * 0.5).max(STEP.0)
}

pub fn coarser(step: f32) -> f32 {
    (step * 2.0).min(STEP.1)
}

/// The step as drawn: doubled until the lines are far enough apart.
pub fn visible_step(step: f32, zoom: f32) -> f32 {
    let mut s = step;
    while s * zoom < MIN_SPACING {
        s *= 2.0;
    }
    s
}

/// The positions of the lines between `from` and `to`.
pub fn lines(step: f32, from: f32, to: f32) -> impl Iterator<Item = (f32, Weight)> {
    let (a, b) = ((from / step).ceil() as i64, (to / step).floor() as i64);
    (a..=b).map(move |i| {
        let w = match i {
            0 => Weight::Axis,
            i if i % MAJOR == 0 => Weight::Major,
            _ => Weight::Minor,
        };
        (i as f32 * step, w)
    })
}

/// The point of the grid nearest to `p`.
pub fn snap(p: Vec2, step: f32) -> Vec2 {
    (p / step).round() * step
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn steps_stay_in_range() {
        assert_eq!(finer(STEP.0), STEP.0);
        assert_eq!(coarser(STEP.1), STEP.1);
        assert_eq!(coarser(finer(1.0)), 1.0);
    }

    #[test]
    fn far_views_get_fewer_lines() {
        assert_eq!(visible_step(1.0, 10.0), 1.0);
        assert_eq!(visible_step(1.0, 1.0), 8.0);
    }

    #[test]
    fn lines_cover_the_range_on_both_sides_of_the_origin() {
        let l: Vec<_> = lines(0.5, -4.2, 1.1).collect();
        assert_eq!(l.first(), Some(&(-4.0, Weight::Major)));
        assert_eq!(l.last(), Some(&(1.0, Weight::Minor)));
        assert_eq!(l.len(), 11);
        assert!(l.contains(&(0.0, Weight::Axis)));
    }

    #[test]
    fn snapping_rounds_to_the_nearest_point() {
        assert_eq!(snap(Vec2::new(0.6, -0.9), 0.5), Vec2::new(0.5, -1.0));
    }
}
