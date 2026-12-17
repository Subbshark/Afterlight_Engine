// Copyright (c) 2026 Westward Studio. All Rights Reserved.
//! Pose feature extraction: turns a clip's sampled motion into one feature row per sample.
//!
//! The caller (C++) samples the clip at a fixed rate and hands over, per sample, the character root's position and
//! planar facing and the positions of the joints the schema names, all in one common space. A [`Block`] says which
//! quantity to read and at which sample offset; a row is the blocks laid end to end. Everything is expressed in the
//! character's own frame at the row's sample (origin at the root, +Z along its facing), so a pose looks the same
//! wherever and however it faces in the clip.

use crate::math::{atan2_f64, sqrt_f32};
use crate::{PD_ERR_BAD_ARG, PD_ERR_CAPACITY, PD_ERR_LIMIT, PD_ERR_NON_FINITE};

/// A joint's position relative to the root (3 values).
pub const KIND_JOINT_POSITION: u32 = 0;
/// A joint's velocity in metres per second (3 values).
pub const KIND_JOINT_VELOCITY: u32 = 1;
/// The root's velocity in metres per second (3 values).
pub const KIND_ROOT_VELOCITY: u32 = 2;
/// The root's ground position (x, z) at the offset sample, relative to the row's root (2 values).
pub const KIND_TRAJECTORY_POSITION: u32 = 3;
/// The root's facing (x, z) at the offset sample, relative to the row's facing (2 values).
pub const KIND_TRAJECTORY_FACING: u32 = 4;

/// The root's facing at the offset sample as a signed angle from the row's facing, in radians, positive to the
/// right (+x), in `(-pi, pi]` (1 value). It wraps at half a turn, so use it for turns, not for a full circle.
pub const KIND_FACING_ANGLE: u32 = 5;
/// Seconds from the start of the clip to the offset sample; a looping clip wraps (1 value).
pub const KIND_CLIP_TIME: u32 = 6;
/// The distance in metres between two joints at the offset sample (1 value).
pub const KIND_JOINT_DISTANCE: u32 = 7;

/// A joint's orientation relative to the root's facing: its local X and Y axes, each as a unit vector in the root's
/// frame (6 values; a continuous form of a rotation, with no wrap-around and no sign ambiguity).
pub const KIND_JOINT_ROTATION: u32 = 8;
/// A joint's acceleration in metres per second squared, in the root's frame (3 values).
pub const KIND_JOINT_ACCELERATION: u32 = 9;
/// A joint's angular velocity as a vector (axis times radians per second) in the root's frame (3 values).
pub const KIND_ANGULAR_VELOCITY: u32 = 10;

/// How much a joint is on the ground: 1 at the lowest height the joint reaches in the clip, falling to 0 at
/// `parameter` metres above it (1 value). The ground is the joint's own lowest point in the clip, so no ground height
/// is assumed.
pub const KIND_FOOT_CONTACT: u32 = 11;
/// The phase of a stride from two feet: how far the first foot is ahead of the second along the heading, and how fast
/// that is changing, each divided by its largest magnitude in the clip (2 values). For a steady stride these are the
/// sine and cosine of the phase.
pub const KIND_GAIT_PHASE: u32 = 12;
/// A value the caller worked out for every sample of the clip (a marker's time-to-go, a curve): block `joint` is the
/// index of its series in the clip's signals (1 value). Used for time to marker.
pub const KIND_TIME_TO_MARKER: u32 = 13;
/// Like [`KIND_TIME_TO_MARKER`], for a named curve's value (1 value).
pub const KIND_CURVE_VALUE: u32 = 14;
/// A dimension that always holds 0 (1 value): filler that moves the blocks after it onto an aligned position in the
/// row. It names nothing and reads nothing.
pub const KIND_ALIGNMENT_PAD: u32 = 15;

/// The most feature values one row may hold.
pub const MAX_DIMENSIONS: usize = 256;
/// The most blocks one schema may expand to.
pub const MAX_BLOCKS: usize = 256;
/// The most samples one clip may have.
pub const MAX_CLIP_SAMPLES: usize = 1 << 22;
/// How far a facing vector's length may be from 1.
const FACING_TOLERANCE: f32 = 1.0e-3;
/// How far a quaternion's squared length may be from 1.
const ROTATION_TOLERANCE: f32 = 1.0e-2;

/// One quantity read at one sample offset.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Block {
    pub kind: u32,
    /// Index into the clip's joint list, or (for the signal kinds) into its signals; must be 0 for kinds that name
    /// neither.
    pub joint: u32,
    /// The second joint of a [`KIND_JOINT_DISTANCE`] block; must be 0 for every other kind.
    pub other_joint: u32,
    /// The height of a [`KIND_FOOT_CONTACT`] block in metres (above 0); must be 0 for every other kind.
    pub parameter: f32,
    /// Samples from the row's own sample (negative is the past).
    pub offset_samples: i32,
    /// Applied to this block's values after normalization (see the database image); carried here so a schema's
    /// blocks are one list.
    pub weight: f32,
}

/// A clip's sampled motion, borrowed.
pub struct Clip<'a> {
    pub sample_count: usize,
    pub joint_count: usize,
    /// Whether sample `sample_count - 1` is followed by sample 0.
    pub looping: bool,
    /// `sample_count * 3`: the root's position.
    pub root_position: &'a [f32],
    /// Authored translation per cycle; zero for in-place or yaw-discontinuous loops.
    pub cycle_translation: [f32; 3],
    /// `sample_count * 2`: the root's facing on the ground plane as a unit vector (x, z).
    pub root_forward: &'a [f32],
    /// `sample_count * joint_count * 3`: the named joints' positions, in the same space as the root.
    pub joint_position: &'a [f32],
    /// `sample_count * joint_count * 4`: the named joints' orientations as unit quaternions (x, y, z, w) in the same
    /// space as the positions. May be empty when no block reads an orientation.
    pub joint_rotation: &'a [f32],
    /// `sample_count * signal_count`: per-sample values the caller worked out, series after series within a sample.
    pub signals: &'a [f32],
    pub signal_count: usize,
}

/// The number of values a block of `kind` produces, or `None` for an unknown kind.
pub fn kind_dimensions(kind: u32) -> Option<usize> {
    match kind {
        KIND_JOINT_POSITION | KIND_JOINT_VELOCITY | KIND_ROOT_VELOCITY => Some(3),
        KIND_TRAJECTORY_POSITION | KIND_TRAJECTORY_FACING => Some(2),
        KIND_FACING_ANGLE | KIND_CLIP_TIME | KIND_JOINT_DISTANCE | KIND_TIME_TO_MARKER | KIND_CURVE_VALUE => Some(1),
        KIND_JOINT_ACCELERATION | KIND_ANGULAR_VELOCITY => Some(3),
        KIND_FOOT_CONTACT | KIND_ALIGNMENT_PAD => Some(1),
        KIND_GAIT_PHASE => Some(2),
        KIND_JOINT_ROTATION => Some(6),
        _ => None,
    }
}

/// The values one row holds for `blocks`, or the status code that says why the list is not acceptable.
pub fn dimensions(blocks: &[Block]) -> Result<usize, i32> {
    if blocks.is_empty() || blocks.len() > MAX_BLOCKS {
        return Err(PD_ERR_BAD_ARG);
    }
    let mut total = 0usize;
    for block in blocks {
        let Some(count) = kind_dimensions(block.kind) else {
            return Err(PD_ERR_BAD_ARG);
        };
        if !block.weight.is_finite() || block.weight < 0.0 {
            return Err(PD_ERR_BAD_ARG);
        }
        if !names_joint(block.kind) && !names_signal(block.kind) && block.joint != 0 {
            return Err(PD_ERR_BAD_ARG);
        }
        if !names_other_joint(block.kind) && block.other_joint != 0 {
            return Err(PD_ERR_BAD_ARG);
        }
        if !block.parameter.is_finite() || (block.kind == KIND_FOOT_CONTACT) != (block.parameter > 0.0) || block.parameter < 0.0 {
            return Err(PD_ERR_BAD_ARG);
        }
        total += count;
    }
    if total > MAX_DIMENSIONS {
        return Err(PD_ERR_LIMIT);
    }
    Ok(total)
}

/// Whether blocks of `kind` read the joint named by `joint`.
fn names_joint(kind: u32) -> bool {
    matches!(
        kind,
        KIND_JOINT_POSITION
            | KIND_JOINT_VELOCITY
            | KIND_JOINT_DISTANCE
            | KIND_JOINT_ROTATION
            | KIND_JOINT_ACCELERATION
            | KIND_ANGULAR_VELOCITY
            | KIND_FOOT_CONTACT
            | KIND_GAIT_PHASE
    )
}

/// Whether blocks of `kind` read the series of the clip's signals that `joint` indexes.
fn names_signal(kind: u32) -> bool {
    kind == KIND_TIME_TO_MARKER || kind == KIND_CURVE_VALUE
}

/// Whether blocks of `kind` read the joint named by `other_joint`.
fn names_other_joint(kind: u32) -> bool {
    kind == KIND_JOINT_DISTANCE || kind == KIND_GAIT_PHASE
}

/// Whether blocks of `kind` read the joints' orientations.
fn needs_rotation(kind: u32) -> bool {
    kind == KIND_JOINT_ROTATION || kind == KIND_ANGULAR_VELOCITY
}

fn all_finite(values: &[f32]) -> bool {
    values.iter().all(|value| value.is_finite())
}

/// The sample an offset from `index` lands on, or `None` when it falls off a clip that does not loop.
fn resolve(index: usize, offset: i64, count: usize, looping: bool) -> Option<usize> {
    let target = index as i64 + offset;
    if looping {
        Some(target.rem_euclid(count as i64) as usize)
    } else if target >= 0 && (target as usize) < count {
        Some(target as usize)
    } else {
        None
    }
}

/// A point or direction `(dx, dy, dz)` turned into the frame whose forward is `(fx, fz)`: x across, z ahead.
fn to_frame(dx: f32, dy: f32, dz: f32, forward: (f32, f32)) -> [f32; 3] {
    let (fx, fz) = forward;
    [dx * fz - dz * fx, dy, dx * fx + dz * fz]
}

/// The velocity of a position track at sample `at`, in the units of `value` per second.
fn velocity(
    at: i64,
    count: usize,
    looping: bool,
    seconds_per_sample: f32,
    value: &dyn Fn(i64) -> [f32; 3],
) -> Option<[f32; 3]> {
    let previous = looping || at > 0;
    let next = looping || at + 1 < count as i64;
    let (from, to, span) = match (previous, next) {
        (true, true) => (at - 1, at + 1, 2.0 * seconds_per_sample),
        (false, true) => (at, at + 1, seconds_per_sample),
        (true, false) => (at - 1, at, seconds_per_sample),
        (false, false) => return None,
    };
    let (a, b) = (value(from), value(to));
    Some([(b[0] - a[0]) / span, (b[1] - a[1]) / span, (b[2] - a[2]) / span])
}

/// Only position features accumulate cycle translation; pose rotations, gait phase,
/// time and events still wrap on the actual authored sample index.
fn unwrapped_position(absolute: i64, count: usize, looping: bool, delta: [f32; 3],
                      read: impl FnOnce(usize) -> [f32; 3]) -> [f32; 3] {
    if !looping { return read(absolute as usize); }
    let cycles = absolute.div_euclid(count as i64) as f32;
    let p = read(absolute.rem_euclid(count as i64) as usize);
    core::array::from_fn(|i| p[i] + cycles * delta[i])
}

/// `v` turned by the unit quaternion `q` (x, y, z, w).
fn rotate(q: [f32; 4], v: [f32; 3]) -> [f32; 3] {
    let (qx, qy, qz, qw) = (q[0], q[1], q[2], q[3]);
    // t = 2 * (q.xyz x v); v' = v + w * t + q.xyz x t
    let t = [2.0 * (qy * v[2] - qz * v[1]), 2.0 * (qz * v[0] - qx * v[2]), 2.0 * (qx * v[1] - qy * v[0])];
    [
        v[0] + qw * t[0] + (qy * t[2] - qz * t[1]),
        v[1] + qw * t[1] + (qz * t[0] - qx * t[2]),
        v[2] + qw * t[2] + (qx * t[1] - qy * t[0]),
    ]
}

/// `a * b` (apply `b` first, then `a`).
fn multiply(a: [f32; 4], b: [f32; 4]) -> [f32; 4] {
    [
        a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
        a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
        a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2],
    ]
}

/// The rotation that takes `from` to `to`, as an axis times angle (radians), taking the short way round.
fn rotation_between(from: [f32; 4], to: [f32; 4]) -> [f32; 3] {
    let conjugate = [-from[0], -from[1], -from[2], from[3]];
    let mut delta = multiply(to, conjugate);
    if delta[3] < 0.0 {
        delta = [-delta[0], -delta[1], -delta[2], -delta[3]];
    }
    let sine = sqrt_f32(delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2]);
    if sine < 1.0e-7 {
        return [0.0; 3];
    }
    let angle = 2.0 * atan2_f64(sine as f64, delta[3] as f64) as f32;
    let scale = angle / sine;
    [delta[0] * scale, delta[1] * scale, delta[2] * scale]
}

/// Extracts one row per sample into `features` (`sample_count * dims` values, row after row) and sets
/// `valid[i]` to 1 when every block of row `i` could be read, else 0 (the row is then all zeros). A row is invalid
/// when an offset lands outside a clip that does not loop.
pub fn extract(
    blocks: &[Block],
    clip: &Clip,
    sample_rate: f32,
    features: &mut [f32],
    valid: &mut [u8],
) -> Result<(), i32> {
    let dims = dimensions(blocks)?;
    let count = clip.sample_count;
    if count == 0 || count > MAX_CLIP_SAMPLES || !(sample_rate.is_finite() && sample_rate > 0.0) {
        return Err(PD_ERR_BAD_ARG);
    }
    for block in blocks {
        if names_joint(block.kind) && (block.joint as usize) >= clip.joint_count {
            return Err(PD_ERR_BAD_ARG);
        }
        if names_other_joint(block.kind) && (block.other_joint as usize) >= clip.joint_count {
            return Err(PD_ERR_BAD_ARG);
        }
        if names_signal(block.kind) && (block.joint as usize) >= clip.signal_count {
            return Err(PD_ERR_BAD_ARG);
        }
    }
    if clip.signals.len() != count.checked_mul(clip.signal_count).ok_or(PD_ERR_LIMIT)? {
        return Err(PD_ERR_BAD_ARG);
    }
    if !all_finite(clip.signals) {
        return Err(PD_ERR_NON_FINITE);
    }
    let joint_values = count.checked_mul(clip.joint_count).and_then(|n| n.checked_mul(3)).ok_or(PD_ERR_LIMIT)?;
    if clip.root_position.len() != count * 3 || clip.root_forward.len() != count * 2 || clip.joint_position.len() != joint_values {
        return Err(PD_ERR_BAD_ARG);
    }
    if features.len() < count * dims || valid.len() < count {
        return Err(PD_ERR_CAPACITY);
    }
    let rotations = blocks.iter().any(|block| needs_rotation(block.kind));
    let rotation_values = joint_values / 3 * 4;
    if (rotations || !clip.joint_rotation.is_empty()) && clip.joint_rotation.len() != rotation_values {
        return Err(PD_ERR_BAD_ARG);
    }
    if !(all_finite(&clip.cycle_translation) && all_finite(clip.root_position) && all_finite(clip.root_forward) && all_finite(clip.joint_position) && all_finite(clip.joint_rotation)) {
        return Err(PD_ERR_NON_FINITE);
    }
    for quaternion in clip.joint_rotation.chunks_exact(4) {
        let length_squared: f32 = quaternion.iter().map(|v| v * v).sum();
        if (length_squared - 1.0).abs() > ROTATION_TOLERANCE {
            return Err(PD_ERR_BAD_ARG);
        }
    }
    for sample in 0..count {
        let (fx, fz) = (clip.root_forward[sample * 2], clip.root_forward[sample * 2 + 1]);
        if ((fx * fx + fz * fz) - 1.0).abs() > FACING_TOLERANCE {
            return Err(PD_ERR_BAD_ARG);
        }
    }

    let seconds_per_sample = 1.0 / sample_rate;
    let root = |i: usize| [clip.root_position[i * 3], clip.root_position[i * 3 + 1], clip.root_position[i * 3 + 2]];
    let forward = |i: usize| (clip.root_forward[i * 2], clip.root_forward[i * 2 + 1]);
    let joint = |i: usize, j: usize| {
        let base = (i * clip.joint_count + j) * 3;
        [clip.joint_position[base], clip.joint_position[base + 1], clip.joint_position[base + 2]]
    };

    // What a block needs from the whole clip: a foot's lowest point, and the largest stride separation and rate.
    let mut ground = [0.0f32; MAX_BLOCKS];
    let mut separation_peak = [0.0f32; MAX_BLOCKS];
    let mut rate_peak = [0.0f32; MAX_BLOCKS];
    let seconds = seconds_per_sample;
    let separation = |i: usize, a: usize, b: usize| {
        let (pa, pb) = (joint(i, a), joint(i, b));
        let (fx, fz) = forward(i);
        (pa[0] - pb[0]) * fx + (pa[2] - pb[2]) * fz
    };
    let separation_rate = |i: usize, a: usize, b: usize| -> Option<f32> {
        let (previous, next) = (resolve(i, -1, count, clip.looping), resolve(i, 1, count, clip.looping));
        let (from, to, span) = match (previous, next) {
            (Some(p), Some(n)) => (p, n, 2.0 * seconds),
            (None, Some(n)) => (i, n, seconds),
            (Some(p), None) => (p, i, seconds),
            (None, None) => return None,
        };
        Some((separation(to, a, b) - separation(from, a, b)) / span)
    };
    for (index, block) in blocks.iter().enumerate() {
        if block.kind == KIND_FOOT_CONTACT {
            let j = block.joint as usize;
            ground[index] = (0..count).map(|i| joint(i, j)[1]).fold(f32::INFINITY, f32::min);
        } else if block.kind == KIND_GAIT_PHASE {
            let (a, b) = (block.joint as usize, block.other_joint as usize);
            separation_peak[index] = (0..count).map(|i| separation(i, a, b).abs()).fold(0.0, f32::max);
            rate_peak[index] = (0..count).filter_map(|i| separation_rate(i, a, b)).map(f32::abs).fold(0.0, f32::max);
        }
    }

    for sample in 0..count {
        let row = &mut features[sample * dims..(sample + 1) * dims];
        let frame = forward(sample);
        let origin = root(sample);
        let mut cursor = 0usize;
        let mut readable = true;
        for (block_index, block) in blocks.iter().enumerate() {
            let Some(at) = resolve(sample, block.offset_samples as i64, count, clip.looping) else {
                readable = false;
                break;
            };
            let absolute = sample as i64 + i64::from(block.offset_samples);
            let read_root = |i| unwrapped_position(i, count, clip.looping, clip.cycle_translation, root);
            let read_joint = |i| unwrapped_position(i, count, clip.looping, clip.cycle_translation,
                                                    |j| joint(j, block.joint as usize));
            match block.kind {
                KIND_JOINT_POSITION => {
                    let p = read_joint(absolute);
                    let v = to_frame(p[0] - origin[0], p[1] - origin[1], p[2] - origin[2], frame);
                    row[cursor..cursor + 3].copy_from_slice(&v);
                    cursor += 3;
                }
                KIND_JOINT_VELOCITY | KIND_ROOT_VELOCITY => {
                    let read: &dyn Fn(i64) -> [f32; 3] =
                        if block.kind == KIND_JOINT_VELOCITY { &read_joint } else { &read_root };
                    let Some(v) = velocity(absolute, count, clip.looping, seconds_per_sample, read) else {
                        readable = false;
                        break;
                    };
                    let local = to_frame(v[0], v[1], v[2], frame);
                    row[cursor..cursor + 3].copy_from_slice(&local);
                    cursor += 3;
                }
                KIND_TRAJECTORY_POSITION => {
                    let p = read_root(absolute);
                    let v = to_frame(p[0] - origin[0], 0.0, p[2] - origin[2], frame);
                    row[cursor] = v[0];
                    row[cursor + 1] = v[2];
                    cursor += 2;
                }
                KIND_TRAJECTORY_FACING => {
                    let (gx, gz) = forward(at);
                    let v = to_frame(gx, 0.0, gz, frame);
                    row[cursor] = v[0];
                    row[cursor + 1] = v[2];
                    cursor += 2;
                }
                KIND_FACING_ANGLE => {
                    let (gx, gz) = forward(at);
                    let v = to_frame(gx, 0.0, gz, frame);
                    row[cursor] = atan2_f64(v[0] as f64, v[2] as f64) as f32;
                    cursor += 1;
                }
                KIND_CLIP_TIME => {
                    row[cursor] = at as f32 / sample_rate;
                    cursor += 1;
                }
                KIND_ALIGNMENT_PAD => {
                    row[cursor] = 0.0;
                    cursor += 1;
                }
                KIND_TIME_TO_MARKER | KIND_CURVE_VALUE => {
                    row[cursor] = clip.signals[at * clip.signal_count + block.joint as usize];
                    cursor += 1;
                }
                KIND_JOINT_ROTATION => {
                    let j = block.joint as usize;
                    let base = (at * clip.joint_count + j) * 4;
                    let q = [clip.joint_rotation[base], clip.joint_rotation[base + 1], clip.joint_rotation[base + 2], clip.joint_rotation[base + 3]];
                    let x_axis = rotate(q, [1.0, 0.0, 0.0]);
                    let y_axis = rotate(q, [0.0, 1.0, 0.0]);
                    let fx = to_frame(x_axis[0], x_axis[1], x_axis[2], frame);
                    let fy = to_frame(y_axis[0], y_axis[1], y_axis[2], frame);
                    row[cursor..cursor + 3].copy_from_slice(&fx);
                    row[cursor + 3..cursor + 6].copy_from_slice(&fy);
                    cursor += 6;
                }
                KIND_JOINT_ACCELERATION => {
                    if !clip.looping && (at == 0 || at + 1 >= count) {
                        readable = false;
                        break;
                    }
                    let (a, b, c) = (read_joint(absolute - 1), read_joint(absolute), read_joint(absolute + 1));
                    let scale = 1.0 / (seconds_per_sample * seconds_per_sample);
                    let v = to_frame(
                        (a[0] - 2.0 * b[0] + c[0]) * scale,
                        (a[1] - 2.0 * b[1] + c[1]) * scale,
                        (a[2] - 2.0 * b[2] + c[2]) * scale,
                        frame,
                    );
                    row[cursor..cursor + 3].copy_from_slice(&v);
                    cursor += 3;
                }
                KIND_ANGULAR_VELOCITY => {
                    let j = block.joint as usize;
                    let quaternion = |i: usize| {
                        let base = (i * clip.joint_count + j) * 4;
                        [clip.joint_rotation[base], clip.joint_rotation[base + 1], clip.joint_rotation[base + 2], clip.joint_rotation[base + 3]]
                    };
                    let (previous, next) = (resolve(at, -1, count, clip.looping), resolve(at, 1, count, clip.looping));
                    let (from, to, span) = match (previous, next) {
                        (Some(p), Some(n)) => (p, n, 2.0 * seconds_per_sample),
                        (None, Some(n)) => (at, n, seconds_per_sample),
                        (Some(p), None) => (p, at, seconds_per_sample),
                        (None, None) => {
                            readable = false;
                            break;
                        }
                    };
                    let turn = rotation_between(quaternion(from), quaternion(to));
                    let v = to_frame(turn[0] / span, turn[1] / span, turn[2] / span, frame);
                    row[cursor..cursor + 3].copy_from_slice(&v);
                    cursor += 3;
                }
                KIND_FOOT_CONTACT => {
                    let height = joint(at, block.joint as usize)[1] - ground[block_index];
                    row[cursor] = (1.0 - height / block.parameter).clamp(0.0, 1.0);
                    cursor += 1;
                }
                KIND_GAIT_PHASE => {
                    let (a, b) = (block.joint as usize, block.other_joint as usize);
                    let Some(rate) = separation_rate(at, a, b) else {
                        readable = false;
                        break;
                    };
                    let scaled = |value: f32, peak: f32| if peak > 1.0e-6 { value / peak } else { 0.0 };
                    row[cursor] = scaled(separation(at, a, b), separation_peak[block_index]);
                    row[cursor + 1] = scaled(rate, rate_peak[block_index]);
                    cursor += 2;
                }
                _ => {
                    // KIND_JOINT_DISTANCE: dimensions() has refused every other kind.
                    let (a, b) = (joint(at, block.joint as usize), joint(at, block.other_joint as usize));
                    let (dx, dy, dz) = (a[0] - b[0], a[1] - b[1], a[2] - b[2]);
                    row[cursor] = sqrt_f32(dx * dx + dy * dy + dz * dz);
                    cursor += 1;
                }
            }
        }
        if readable {
            if !all_finite(row) { return Err(PD_ERR_NON_FINITE); }
            valid[sample] = 1;
        } else {
            valid[sample] = 0;
            for value in row.iter_mut() {
                *value = 0.0;
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    const RATE: f32 = 10.0;

    /// A character walking along +Z at 1 m/s facing +Z, with one joint 1 m up and 0.5 m ahead of the root.
    fn walking(count: usize) -> (Vec<f32>, Vec<f32>, Vec<f32>) {
        let mut root = Vec::new();
        let mut forward = Vec::new();
        let mut joint = Vec::new();
        for i in 0..count {
            let z = i as f32 / RATE;
            root.extend_from_slice(&[0.0, 0.9, z]);
            forward.extend_from_slice(&[0.0, 1.0]);
            joint.extend_from_slice(&[0.2, 1.9, z + 0.5]);
        }
        (root, forward, joint)
    }

    fn run(blocks: &[Block], clip: &Clip) -> (Vec<f32>, Vec<u8>, usize) {
        let dims = dimensions(blocks).unwrap();
        let mut features = vec![7.0f32; clip.sample_count * dims];
        let mut valid = vec![9u8; clip.sample_count];
        extract(blocks, clip, RATE, &mut features, &mut valid).unwrap();
        (features, valid, dims)
    }

    fn block(kind: u32, joint: u32, offset: i32) -> Block {
        Block { kind, joint, other_joint: 0, parameter: 0.0, offset_samples: offset, weight: 1.0 }
    }

    #[test]
    fn alignment_pad_is_a_zero_dimension_between_blocks() {
        let (root, forward, joint) = walking(20);
        let clip = Clip { sample_count: 20, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &[], signals: &[], signal_count: 0 };
        let blocks = [block(KIND_ROOT_VELOCITY, 0, 0), block(KIND_ALIGNMENT_PAD, 0, 0), block(KIND_ALIGNMENT_PAD, 0, 0), block(KIND_ROOT_VELOCITY, 0, 0)];
        let (features, valid, dims) = run(&blocks, &clip);
        assert_eq!(dims, 8);
        for (row, ok) in features.chunks(dims).zip(&valid) {
            if *ok == 1 {
                assert_eq!(row[3], 0.0);
                assert_eq!(row[4], 0.0);
                assert_eq!(&row[0..3], &row[5..8]);
            }
        }
        assert_eq!(extract(&[block(KIND_ALIGNMENT_PAD, 1, 0)], &clip, RATE, &mut vec![0.0; 64], &mut vec![0u8; 64]), Err(PD_ERR_BAD_ARG));
    }

    fn assert_close(actual: &[f32], expected: &[f32]) {
        assert_eq!(actual.len(), expected.len());
        for (a, e) in actual.iter().zip(expected) {
            assert!((a - e).abs() < 1.0e-4, "{actual:?} vs {expected:?}");
        }
    }

    #[test]
    fn walking_straight_reads_as_a_constant_pose_and_velocity() {
        let (root, forward, joint) = walking(20);
        let clip = Clip { sample_count: 20, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &[], signals: &[], signal_count: 0 };
        let blocks = [
            block(KIND_JOINT_POSITION, 0, 0),
            block(KIND_JOINT_VELOCITY, 0, 0),
            block(KIND_ROOT_VELOCITY, 0, 0),
            block(KIND_TRAJECTORY_POSITION, 0, 5),
            block(KIND_TRAJECTORY_FACING, 0, 5),
        ];
        let (features, valid, dims) = run(&blocks, &clip);
        assert_eq!(dims, 13);
        for sample in 0..15 {
            assert_eq!(valid[sample], 1, "{sample}");
            let row = &features[sample * dims..(sample + 1) * dims];
            // Joint: 0.2 across, 1.0 up, 0.5 ahead. Velocities: 1 m/s ahead. In 5 samples: 0.5 m ahead, facing ahead.
            assert_close(row, &[0.2, 1.0, 0.5, 0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.5, 0.0, 1.0]);
        }
        for sample in 15..20 {
            assert_eq!(valid[sample], 0, "{sample}");
            assert!(features[sample * dims..(sample + 1) * dims].iter().all(|v| *v == 0.0));
        }
    }

    #[test]
    fn a_rotated_character_sees_the_same_pose() {
        // The same walk turned a quarter turn: facing +X. The features must not change.
        let count = 12;
        let (root, forward, joint) = walking(count);
        let rotate = |x: f32, z: f32| (z, -x); // quarter turn about Y taking +Z to +X
        let mut root2 = Vec::new();
        let mut forward2 = Vec::new();
        let mut joint2 = Vec::new();
        for i in 0..count {
            let (x, z) = rotate(root[i * 3], root[i * 3 + 2]);
            root2.extend_from_slice(&[x + 10.0, root[i * 3 + 1], z - 4.0]);
            let (fx, fz) = rotate(forward[i * 2], forward[i * 2 + 1]);
            forward2.extend_from_slice(&[fx, fz]);
            let (jx, jz) = rotate(joint[i * 3], joint[i * 3 + 2]);
            joint2.extend_from_slice(&[jx + 10.0, joint[i * 3 + 1], jz - 4.0]);
        }
        let blocks = [block(KIND_JOINT_POSITION, 0, 0), block(KIND_JOINT_VELOCITY, 0, 0), block(KIND_TRAJECTORY_POSITION, 0, 3)];
        let a = Clip { sample_count: count, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &[], signals: &[], signal_count: 0 };
        let b = Clip { sample_count: count, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root2, root_forward: &forward2, joint_position: &joint2, joint_rotation: &[], signals: &[], signal_count: 0 };
        let (fa, va, _) = run(&blocks, &a);
        let (fb, vb, _) = run(&blocks, &b);
        assert_eq!(va, vb);
        assert_close(&fa, &fb);
    }

    #[test]
    fn a_turn_shows_in_the_trajectory_facing_and_position() {
        // Root stays put and turns 90 degrees over 4 samples: facing +Z, then +X after 4 samples.
        let mut root = Vec::new();
        let mut forward = Vec::new();
        for i in 0..5 {
            root.extend_from_slice(&[0.0, 0.0, 0.0]);
            let angle = (i as f32) * core::f32::consts::FRAC_PI_2 / 4.0;
            forward.extend_from_slice(&[angle.sin(), angle.cos()]);
        }
        let clip = Clip { sample_count: 5, joint_count: 0, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &[], joint_rotation: &[], signals: &[], signal_count: 0 };
        let (features, valid, dims) = run(&[block(KIND_TRAJECTORY_FACING, 0, 4)], &clip);
        assert_eq!((dims, valid[0], valid[1]), (2, 1, 0));
        // Seen from sample 0 (facing +Z), the character at sample 4 faces +X: x = 1, z = 0.
        assert_close(&features[0..2], &[1.0, 0.0]);
    }

    #[test]
    fn past_offsets_and_looping() {
        let (root, forward, joint) = walking(8);
        let blocks = [block(KIND_TRAJECTORY_POSITION, 0, -2)];
        let open = Clip { sample_count: 8, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &[], signals: &[], signal_count: 0 };
        let (features, valid, _) = run(&blocks, &open);
        assert_eq!(valid, vec![0, 0, 1, 1, 1, 1, 1, 1]);
        assert_close(&features[2 * 2..3 * 2], &[0.0, -0.2]);

        // Looping wraps: every row is valid, and a velocity at the seam reads across it.
        let looped = Clip { looping: true, ..open };
        let (features, valid, _) = run(&[block(KIND_ROOT_VELOCITY, 0, 0)], &looped);
        assert!(valid.iter().all(|v| *v == 1));
        assert_close(&features[3..6], &[0.0, 0.0, 1.0]); // an interior row is still 1 m/s ahead
    }

    #[test]
    fn travelling_loop_keeps_future_past_velocity_and_joint_phase_across_the_seam() {
        let (root, forward, joint) = walking(8);
        let clip = Clip { sample_count: 8, joint_count: 1, looping: true, cycle_translation: [0.0, 0.0, 0.8],
            root_position: &root, root_forward: &forward, joint_position: &joint,
            joint_rotation: &[], signals: &[], signal_count: 0 };
        let (path, valid, _) = run(&[block(KIND_TRAJECTORY_POSITION, 0, 2), block(KIND_TRAJECTORY_POSITION, 0, -10)], &clip);
        assert!(valid.iter().all(|&v| v == 1));
        for row in path.chunks_exact(4) {
            assert_close(row, &[0.0, 0.2, 0.0, -1.0]);
        }
        let (speed, _, _) = run(&[block(KIND_ROOT_VELOCITY, 0, 0), block(KIND_JOINT_VELOCITY, 0, -1)], &clip);
        for row in speed.chunks_exact(6) {
            assert_close(row, &[0.0, 0.0, 1.0, 0.0, 0.0, 1.0]);
        }
        let (accel, _, _) = run(&[block(KIND_JOINT_ACCELERATION, 0, 1)], &clip);
        for row in accel.chunks_exact(3) { assert_close(row, &[0.0, 0.0, 0.0]); }
    }

    #[test]
    fn velocity_uses_one_sided_differences_at_the_ends() {
        let (root, forward, joint) = walking(6);
        let clip = Clip { sample_count: 6, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &[], signals: &[], signal_count: 0 };
        let (features, valid, _) = run(&[block(KIND_ROOT_VELOCITY, 0, 0)], &clip);
        assert!(valid.iter().all(|v| *v == 1));
        assert_close(&features[0..3], &[0.0, 0.0, 1.0]);
        assert_close(&features[15..18], &[0.0, 0.0, 1.0]);

        let one = Clip { sample_count: 1, joint_count: 0, looping: false, cycle_translation: [0.0; 3], root_position: &root[0..3], root_forward: &forward[0..2], joint_position: &[], joint_rotation: &[], signals: &[], signal_count: 0 };
        let (_, valid, _) = run(&[block(KIND_ROOT_VELOCITY, 0, 0)], &one);
        assert_eq!(valid, vec![0]);
    }

    #[test]
    fn bad_input_is_refused_with_a_status() {
        let (root, forward, joint) = walking(4);
        let clip = Clip { sample_count: 4, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &[], signals: &[], signal_count: 0 };
        let mut features = vec![0.0f32; 4 * 3];
        let mut valid = vec![0u8; 4];
        let position = [block(KIND_JOINT_POSITION, 0, 0)];

        assert_eq!(extract(&[], &clip, RATE, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));
        assert_eq!(extract(&[block(99, 0, 0)], &clip, RATE, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));
        assert_eq!(extract(&[block(KIND_JOINT_POSITION, 1, 0)], &clip, RATE, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));
        assert_eq!(extract(&[block(KIND_ROOT_VELOCITY, 1, 0)], &clip, RATE, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));
        assert_eq!(extract(&[Block { weight: -1.0, ..position[0] }], &clip, RATE, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));
        assert_eq!(extract(&[Block { weight: f32::NAN, ..position[0] }], &clip, RATE, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));
        assert_eq!(extract(&position, &clip, 0.0, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));
        assert_eq!(extract(&position, &clip, f32::NAN, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));
        assert_eq!(extract(&position, &clip, RATE, &mut features[..11], &mut valid), Err(PD_ERR_CAPACITY));
        assert_eq!(extract(&position, &clip, RATE, &mut features, &mut valid[..3]), Err(PD_ERR_CAPACITY));

        let short = Clip { root_position: &root[..9], ..Clip { sample_count: 4, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &[], signals: &[], signal_count: 0 } };
        assert_eq!(extract(&position, &short, RATE, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));
        let empty = Clip { sample_count: 0, joint_count: 0, looping: false, cycle_translation: [0.0; 3], root_position: &[], root_forward: &[], joint_position: &[], joint_rotation: &[], signals: &[], signal_count: 0 };
        assert_eq!(extract(&position, &empty, RATE, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));

        let mut bad_root = root.clone();
        bad_root[4] = f32::INFINITY;
        let infinite = Clip { sample_count: 4, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &bad_root, root_forward: &forward, joint_position: &joint, joint_rotation: &[], signals: &[], signal_count: 0 };
        assert_eq!(extract(&position, &infinite, RATE, &mut features, &mut valid), Err(PD_ERR_NON_FINITE));

        let mut bad_forward = forward.clone();
        bad_forward[2] = 0.5;
        bad_forward[3] = 0.5; // length 0.707
        let not_unit = Clip { sample_count: 4, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &bad_forward, joint_position: &joint, joint_rotation: &[], signals: &[], signal_count: 0 };
        assert_eq!(extract(&position, &not_unit, RATE, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));
    }

    #[test]
    fn dimension_totals_are_bounded() {
        let blocks = [block(KIND_JOINT_POSITION, 0, 0); 86]; // 258 values
        assert_eq!(dimensions(&blocks), Err(PD_ERR_LIMIT));
        assert_eq!(dimensions(&blocks[..85]), Ok(255));
        assert_eq!(dimensions(&vec![block(KIND_TRAJECTORY_FACING, 0, 0); MAX_BLOCKS + 1]), Err(PD_ERR_BAD_ARG));
        assert_eq!(kind_dimensions(KIND_TRAJECTORY_POSITION), Some(2));
        assert_eq!(kind_dimensions(KIND_FACING_ANGLE), Some(1));
        assert_eq!(kind_dimensions(KIND_JOINT_ROTATION), Some(6));
        assert_eq!(kind_dimensions(KIND_GAIT_PHASE), Some(2));
        assert_eq!(kind_dimensions(KIND_TIME_TO_MARKER), Some(1));
        assert_eq!(kind_dimensions(KIND_ALIGNMENT_PAD), Some(1));
        assert_eq!(kind_dimensions(16), None);
    }

    #[test]
    fn facing_angle_reads_the_turn_and_wraps_at_half_a_turn() {
        // Turns 90 degrees to the right over 4 samples: from sample 0 the facing at sample 4 is +pi/2 to the right.
        let mut root = Vec::new();
        let mut forward = Vec::new();
        for i in 0..5 {
            root.extend_from_slice(&[0.0, 0.0, 0.0]);
            let angle = (i as f32) * core::f32::consts::FRAC_PI_2 / 4.0;
            forward.extend_from_slice(&[angle.sin(), angle.cos()]);
        }
        let clip = Clip { sample_count: 5, joint_count: 0, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &[], joint_rotation: &[], signals: &[], signal_count: 0 };
        let (features, valid, dims) = run(&[block(KIND_FACING_ANGLE, 0, 4), block(KIND_FACING_ANGLE, 0, 0)], &clip);
        assert_eq!((dims, valid[0], valid[1]), (2, 1, 0));
        assert_close(&features[0..2], &[core::f32::consts::FRAC_PI_2, 0.0]);
    }

    #[test]
    fn clip_time_is_the_offset_samples_time_and_wraps_in_a_loop() {
        let (root, forward, joint) = walking(10);
        let open = Clip { sample_count: 10, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &[], signals: &[], signal_count: 0 };
        let (features, valid, _) = run(&[block(KIND_CLIP_TIME, 0, 0)], &open);
        assert!(valid.iter().all(|v| *v == 1));
        assert_close(&features[3..4], &[0.3]);
        let looped = Clip { looping: true, ..open };
        let (features, _, _) = run(&[block(KIND_CLIP_TIME, 0, 3)], &looped);
        assert_close(&features[8..9], &[0.1]); // sample 8 + 3 wraps to sample 1
    }

    #[test]
    fn joint_distance_is_the_length_between_two_joints() {
        let (root, forward, _) = walking(3);
        // Two joints: (0, 0, 0) and (3, 4, 0) at every sample.
        let mut joints = Vec::new();
        for _ in 0..3 {
            joints.extend_from_slice(&[0.0, 0.0, 0.0, 3.0, 4.0, 0.0]);
        }
        let clip = Clip { sample_count: 3, joint_count: 2, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joints, joint_rotation: &[], signals: &[], signal_count: 0 };
        let blocks = [Block { kind: KIND_JOINT_DISTANCE, joint: 0, other_joint: 1, parameter: 0.0, offset_samples: 0, weight: 1.0 }];
        let (features, valid, dims) = run(&blocks, &clip);
        assert_eq!((dims, valid.as_slice()), (1, &[1u8, 1, 1][..]));
        assert_close(&features, &[5.0, 5.0, 5.0]);
        // The second joint must exist, and only this kind may name one.
        let mut f = vec![0.0f32; 3];
        let mut v = vec![0u8; 3];
        let missing = [Block { other_joint: 2, ..blocks[0] }];
        assert_eq!(extract(&missing, &clip, RATE, &mut f, &mut v), Err(PD_ERR_BAD_ARG));
        assert_eq!(dimensions(&[Block { kind: KIND_JOINT_POSITION, other_joint: 1, ..blocks[0] }]), Err(PD_ERR_BAD_ARG));
        assert_eq!(dimensions(&[Block { kind: KIND_CLIP_TIME, joint: 1, ..blocks[0] }]), Err(PD_ERR_BAD_ARG));
    }

    /// A unit quaternion for a turn of `angle` radians about the unit axis `(x, y, z)`.
    fn turn(angle: f32, axis: [f32; 3]) -> [f32; 4] {
        let half = angle * 0.5;
        let (s, c) = (half.sin(), half.cos());
        [axis[0] * s, axis[1] * s, axis[2] * s, c]
    }

    #[test]
    fn joint_rotation_is_the_joints_axes_in_the_roots_frame() {
        // The root faces +Z. The joint is turned a quarter turn about Y: its X axis points where +Z points
        // (ahead), and its Y axis stays up.
        let (root, forward, joint) = walking(3);
        let q = turn(core::f32::consts::FRAC_PI_2, [0.0, 1.0, 0.0]);
        let mut rotation = Vec::new();
        for _ in 0..3 {
            rotation.extend_from_slice(&q);
        }
        let clip = Clip { sample_count: 3, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &rotation, signals: &[], signal_count: 0 };
        let (features, valid, dims) = run(&[block(KIND_JOINT_ROTATION, 0, 0)], &clip);
        assert_eq!((dims, valid[1]), (6, 1));
        assert_close(&features[6..12], &[0.0, 0.0, -1.0, 0.0, 1.0, 0.0]);
        // Without orientations the clip is refused, and so is a quaternion that is not a unit.
        let mut f = vec![0.0f32; 3 * 6];
        let mut v = vec![0u8; 3];
        let none = Clip { joint_rotation: &[], ..Clip { sample_count: 3, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &rotation, signals: &[], signal_count: 0 } };
        assert_eq!(extract(&[block(KIND_JOINT_ROTATION, 0, 0)], &none, RATE, &mut f, &mut v), Err(PD_ERR_BAD_ARG));
        let big = [2.0f32, 0.0, 0.0, 0.0].repeat(3);
        let bad = Clip { joint_rotation: &big, ..Clip { sample_count: 3, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &rotation, signals: &[], signal_count: 0 } };
        assert_eq!(extract(&[block(KIND_JOINT_ROTATION, 0, 0)], &bad, RATE, &mut f, &mut v), Err(PD_ERR_BAD_ARG));
    }

    #[test]
    fn a_rotated_character_sees_the_same_joint_rotation_and_angular_velocity() {
        // The same joint motion with the whole character turned a quarter turn about Y.
        let count = 6;
        let (root, forward, joint) = walking(count);
        let mut rotation = Vec::new();
        let mut turned = Vec::new();
        let yaw = turn(core::f32::consts::FRAC_PI_2, [0.0, 1.0, 0.0]);
        for i in 0..count {
            let q = turn(0.2 * i as f32, [1.0, 0.0, 0.0]);
            rotation.extend_from_slice(&q);
            turned.extend_from_slice(&multiply(yaw, q));
        }
        let blocks = [block(KIND_JOINT_ROTATION, 0, 0), block(KIND_ANGULAR_VELOCITY, 0, 0)];
        let a = Clip { sample_count: count, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &rotation, signals: &[], signal_count: 0 };
        let (fa, _, dims) = run(&blocks, &a);
        assert_eq!(dims, 9);
        // Turned: positions and facing rotate with it, as in a_rotated_character_sees_the_same_pose.
        let rot = |x: f32, z: f32| (z, -x);
        let (mut root2, mut forward2, mut joint2) = (Vec::new(), Vec::new(), Vec::new());
        for i in 0..count {
            let (x, z) = rot(root[i * 3], root[i * 3 + 2]);
            root2.extend_from_slice(&[x, root[i * 3 + 1], z]);
            let (fx, fz) = rot(forward[i * 2], forward[i * 2 + 1]);
            forward2.extend_from_slice(&[fx, fz]);
            let (jx, jz) = rot(joint[i * 3], joint[i * 3 + 2]);
            joint2.extend_from_slice(&[jx, joint[i * 3 + 1], jz]);
        }
        let b = Clip { sample_count: count, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root2, root_forward: &forward2, joint_position: &joint2, joint_rotation: &turned, signals: &[], signal_count: 0 };
        let (fb, _, _) = run(&blocks, &b);
        assert_close(&fa, &fb);
        // A steady 0.2 rad per sample about the character's own right axis is 2 rad/s at 10 Hz.
        assert_close(&fa[3 * 9 + 6..3 * 9 + 9], &[2.0, 0.0, 0.0]);
    }

    #[test]
    fn joint_acceleration_is_the_second_difference() {
        // A joint falling with x = t^2: acceleration 2 m/s^2 along +X of the world; the character faces +Z, so it is
        // across the character: x = 2 (the frame's x is the world's -X... checked through the frame function).
        let count = 8;
        let (mut root, mut forward, mut joint) = (Vec::new(), Vec::new(), Vec::new());
        for i in 0..count {
            let t = i as f32 / RATE;
            root.extend_from_slice(&[0.0, 0.0, 0.0]);
            forward.extend_from_slice(&[0.0, 1.0]);
            joint.extend_from_slice(&[t * t, 1.0, 0.0]);
        }
        let clip = Clip { sample_count: count, joint_count: 1, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joint, joint_rotation: &[], signals: &[], signal_count: 0 };
        let (features, valid, _) = run(&[block(KIND_JOINT_ACCELERATION, 0, 0)], &clip);
        assert_eq!((valid[0], valid[1], valid[count - 1]), (0, 1, 0)); // both neighbours are needed
        let expected = to_frame(2.0, 0.0, 0.0, (0.0, 1.0));
        assert_close(&features[3..6], &expected);
    }

    /// Two feet walking: the left foot is ahead by `sin(phase)`, the right the opposite; both rise at the same phase
    /// as their forward speed peaks. Height: a foot is up (0.15 m) while it swings forward.
    fn stride(count: usize, cycle_samples: f32) -> (Vec<f32>, Vec<f32>, Vec<f32>) {
        let mut root = Vec::new();
        let mut forward = Vec::new();
        let mut joints = Vec::new();
        for i in 0..count {
            let phase = 2.0 * core::f32::consts::PI * i as f32 / cycle_samples;
            root.extend_from_slice(&[0.0, 0.9, 0.0]);
            forward.extend_from_slice(&[0.0, 1.0]);
            // joint 0: left foot, joint 1: right foot (opposite phase). z ahead; y lifts when the foot swings forward.
            joints.extend_from_slice(&[0.1, 0.05 + 0.1 * (0.5 - 0.5 * phase.cos()), 0.3 * phase.sin()]);
            joints.extend_from_slice(&[-0.1, 0.05 + 0.1 * (0.5 + 0.5 * phase.cos()), -0.3 * phase.sin()]);
        }
        (root, forward, joints)
    }

    #[test]
    fn gait_phase_is_the_sine_and_cosine_of_a_steady_stride() {
        let count = 40;
        let (root, forward, joints) = stride(count, 20.0);
        let clip = Clip { sample_count: count, joint_count: 2, looping: true, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joints, joint_rotation: &[], signals: &[], signal_count: 0 };
        let blocks = [Block { kind: KIND_GAIT_PHASE, joint: 0, other_joint: 1, parameter: 0.0, offset_samples: 0, weight: 1.0 }];
        let (features, valid, dims) = run(&blocks, &clip);
        assert_eq!(dims, 2);
        assert!(valid.iter().all(|v| *v == 1));
        for i in 0..count {
            let phase = 2.0 * core::f32::consts::PI * i as f32 / 20.0;
            let (s, c) = (features[i * 2], features[i * 2 + 1]);
            assert!((s - phase.sin()).abs() < 2.0e-2, "{i}: {s} vs {}", phase.sin());
            assert!((c - phase.cos()).abs() < 2.0e-2, "{i}: {c} vs {}", phase.cos());
        }
        // An open clip cannot read a rate at no neighbour, but both ends have one side, so every row is valid.
        let open = Clip { looping: false, ..clip };
        let (_, valid, _) = run(&blocks, &open);
        assert!(valid.iter().all(|v| *v == 1));
        // A foot that never moves has no phase: zeros, not NaN.
        let still = vec![0.0f32; count * 2 * 3];
        let flat = Clip { sample_count: count, joint_count: 2, looping: true, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &still, joint_rotation: &[], signals: &[], signal_count: 0 };
        let (features, _, _) = run(&blocks, &flat);
        assert!(features.iter().all(|v| *v == 0.0));
    }

    #[test]
    fn foot_contact_is_one_at_the_feet_lowest_point_and_zero_above_the_height() {
        let count = 20;
        let (root, forward, joints) = stride(count, 20.0);
        let clip = Clip { sample_count: count, joint_count: 2, looping: true, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &joints, joint_rotation: &[], signals: &[], signal_count: 0 };
        let blocks = [Block { kind: KIND_FOOT_CONTACT, joint: 0, other_joint: 0, parameter: 0.1, offset_samples: 0, weight: 1.0 }];
        let (features, _, dims) = run(&blocks, &clip);
        assert_eq!(dims, 1);
        // Left foot: lowest at phase 0 (sample 0), highest (0.1 m up) at half a cycle (sample 10).
        assert_close(&features[0..1], &[1.0]);
        assert_close(&features[10..11], &[0.0]);
        assert_close(&features[5..6], &[0.5]);
        // A height is needed for contact and refused for any other kind.
        assert_eq!(dimensions(&[Block { parameter: 0.0, ..blocks[0] }]), Err(PD_ERR_BAD_ARG));
        assert_eq!(dimensions(&[Block { parameter: f32::NAN, ..blocks[0] }]), Err(PD_ERR_BAD_ARG));
        assert_eq!(dimensions(&[Block { kind: KIND_JOINT_POSITION, ..blocks[0] }]), Err(PD_ERR_BAD_ARG));
    }

    #[test]
    fn signal_kinds_copy_the_callers_series_and_refuse_a_bad_index() {
        let count = 6usize;
        let root: Vec<f32> = (0..count).flat_map(|i| [0.0, 0.0, i as f32 * 0.1]).collect();
        let forward: Vec<f32> = (0..count).flat_map(|_| [0.0, 1.0]).collect();
        // Two series per sample: the first counts up, the second counts down.
        let signals: Vec<f32> = (0..count).flat_map(|i| [i as f32, 10.0 - i as f32]).collect();
        let clip = Clip { sample_count: count, joint_count: 0, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &[], joint_rotation: &[], signals: &signals, signal_count: 2 };
        let blocks = [block(KIND_TIME_TO_MARKER, 1, 0), block(KIND_CURVE_VALUE, 0, 0)];
        assert_eq!(dimensions(&blocks), Ok(2));
        let mut features = vec![0.0f32; count * 2];
        let mut valid = vec![0u8; count];
        extract(&blocks, &clip, 10.0, &mut features, &mut valid).unwrap();
        for i in 0..count {
            assert_eq!(features[i * 2], 10.0 - i as f32);
            assert_eq!(features[i * 2 + 1], i as f32);
        }
        // A series that does not exist, a series of the wrong length, and a non-finite value are refused.
        let beyond = [block(KIND_CURVE_VALUE, 2, 0)];
        assert_eq!(extract(&beyond, &clip, 10.0, &mut features[..count], &mut valid), Err(PD_ERR_BAD_ARG));
        let short = Clip { signals: &signals[..signals.len() - 1], ..Clip { sample_count: count, joint_count: 0, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &[], joint_rotation: &[], signals: &signals, signal_count: 2 } };
        assert_eq!(extract(&blocks, &short, 10.0, &mut features, &mut valid), Err(PD_ERR_BAD_ARG));
        let mut bad = signals.clone();
        bad[3] = f32::NAN;
        let infinite = Clip { signals: &bad, ..Clip { sample_count: count, joint_count: 0, looping: false, cycle_translation: [0.0; 3], root_position: &root, root_forward: &forward, joint_position: &[], joint_rotation: &[], signals: &signals, signal_count: 2 } };
        assert_eq!(extract(&blocks, &infinite, 10.0, &mut features, &mut valid), Err(PD_ERR_NON_FINITE));
        // A signal index on a kind that reads none is refused too.
        assert_eq!(dimensions(&[block(KIND_CLIP_TIME, 1, 0)]), Err(PD_ERR_BAD_ARG));
    }
}
