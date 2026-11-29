//! The sun and the ambient light of a project: the light the compiler bakes into mesh faces,
//! sloped cells and sprite impostors.

use crate::geometry::{dot, norm};

/// The light of the whole game.
#[derive(Debug, Clone, Copy)]
pub struct Lighting {
    /// Unit vector pointing toward the sun (the opposite of the light direction).
    pub to_sun: [f64; 3],
    /// Ambient light in `0.0..=1.0`.
    pub ambient: f64,
}

impl Lighting {
    /// `direction` is the direction the light travels; it does not need to be normalised.
    pub fn new(direction: [f64; 3], ambient: f64) -> Self {
        let n = norm(direction);
        Self { to_sun: [-direction[0] / n, -direction[1] / n, -direction[2] / n], ambient }
    }

    /// Light of a face with unit normal `n`, 0–255: `ambient + (1 - ambient) * max(0, n·sun)`.
    pub fn face_light(&self, n: [f64; 3]) -> u8 {
        let d = dot(n, self.to_sun).max(0.0);
        (255.0 * (self.ambient + (1.0 - self.ambient) * d)).round().clamp(0.0, 255.0) as u8
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn light_follows_sun() {
        let l = Lighting::new([0.0, -1.0, 0.0], 0.25);
        assert_eq!(l.face_light([0.0, 1.0, 0.0]), 255); // facing the sun
        assert_eq!(l.face_light([0.0, -1.0, 0.0]), 64); // away: ambient only
        assert_eq!(l.face_light([1.0, 0.0, 0.0]), 64); // grazing
        let s = std::f64::consts::FRAC_1_SQRT_2;
        assert_eq!(l.face_light([s, s, 0.0]), (255.0 * (0.25 + 0.75 * s)).round() as u8);
    }
}
