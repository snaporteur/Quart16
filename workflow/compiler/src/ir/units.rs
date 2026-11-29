//! Conversions to the engine's units (fixed point, `e_angle`) and rotations in them.

/// Converts metres to 8.8 fixed point, or `None` when out of the `i16` range.
pub fn m_to_8_8(m: f64) -> Option<i16> {
    let q = (m * 256.0).round();
    if q < f64::from(i16::MIN) || q > f64::from(i16::MAX) { None } else { Some(q as i16) }
}

/// Converts a real number to 16.16 fixed point (saturating).
pub fn to_fx(v: f64) -> i32 {
    (v * 65536.0).round().clamp(f64::from(i32::MIN), f64::from(i32::MAX)) as i32
}

/// Converts authored degrees (counter-clockwise seen from above, 0 = north) to an `e_angle`.
pub fn degrees_to_angle(deg: f64) -> u16 {
    ((deg / 360.0 * 65536.0).round() as i64).rem_euclid(65536) as u16
}

/// Rotates `v` by R = Ry(yaw) Rx(pitch) Rz(roll) (`e_angle`s, right-handed about each axis,
/// as the engine's `e_mat3_yaw_pitch_roll`).
pub fn rotate_ypr(v: [f64; 3], yaw: u16, pitch: u16, roll: u16) -> [f64; 3] {
    let a = |e: u16| f64::from(e) / 65536.0 * std::f64::consts::TAU;
    let (sr, cr) = a(roll).sin_cos();
    let (sp, cp) = a(pitch).sin_cos();
    let [x, y, z] = v;
    let (x, y) = (x * cr - y * sr, x * sr + y * cr); // Rz
    let (y, z) = (y * cp - z * sp, y * sp + z * cp); // Rx
    let (x, z) = rotate_y(x, z, yaw);
    [x, y, z]
}

/// Rotates (x, z) by an `e_angle` counter-clockwise seen from above (+X towards -Z).
pub fn rotate_y(x: f64, z: f64, angle: u16) -> (f64, f64) {
    let a = f64::from(angle) / 65536.0 * std::f64::consts::TAU;
    (x * a.cos() + z * a.sin(), -x * a.sin() + z * a.cos())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn angles_are_counter_clockwise_degrees() {
        assert_eq!(degrees_to_angle(0.0), 0);
        assert_eq!(degrees_to_angle(90.0), 0x4000);
        assert_eq!(degrees_to_angle(270.0), 0xC000);
        assert_eq!(degrees_to_angle(-90.0), 0xC000);
        assert_eq!(degrees_to_angle(360.0), 0);
    }
}
