//! Exact 3D rectangular shoebox image-source enumeration, ear geometry and
//! reflection summaries for the native Room Simulator.

use crate::room_data::{clamp, speed_of_sound, RoomState, EAR_HEIGHT_M, EAR_TO_EAR_M};
use std::collections::{HashMap, HashSet};
use std::f64::consts::PI;

const MAX_SUPPORTED_ORDER: i32 = 10;

#[derive(Clone, Debug)]
pub struct EnumerateOptions {
    pub max_order: Option<i32>,
    pub max_time_sec: Option<f64>,
    pub sound_speed: Option<f64>,
}

impl Default for EnumerateOptions {
    fn default() -> Self {
        EnumerateOptions { max_order: None, max_time_sec: None, sound_speed: None }
    }
}

#[derive(Clone, Debug)]
pub struct ImageSource {
    pub order: i32,
    pub x: f64,
    pub y: f64,
    pub z: f64,
    pub distance_m: f64,
    pub delay_ms: f64,
    pub bounces_x: i32,
    pub bounces_y: i32,
    pub bounces_z: i32,
    pub hits_wall: i32,
    pub hits_left_wall: i32,
    pub hits_right_wall: i32,
    pub hits_front_wall: i32,
    pub hits_back_wall: i32,
    pub hits_floor: i32,
    pub hits_ceiling: i32,
}

fn resolve_order(value: Option<i32>, fallback: i32) -> i32 {
    let order = value.unwrap_or(fallback);
    clamp(order as f64, 0.0, MAX_SUPPORTED_ORDER as f64).round() as i32
}

fn resolve_time(value: Option<f64>, fallback: f64) -> f64 {
    match value {
        Some(number) if number.is_finite() && number > 0.0 => number,
        _ => fallback,
    }
}

fn image_1d(source: f64, length: f64, index: i32) -> f64 {
    if index % 2 == 0 {
        index as f64 * length + source
    } else {
        (index + 1) as f64 * length - source
    }
}

fn side_hits(index: i32) -> (i32, i32) {
    if index == 0 {
        return (0, 0);
    }
    let magnitude = index.abs();
    let lower = magnitude / 2;
    let upper = (magnitude + 1) / 2;
    if index < 0 {
        (upper, lower)
    } else {
        (lower, upper)
    }
}

fn finite_cmp(a: f64, b: f64) -> std::cmp::Ordering {
    a.partial_cmp(&b).unwrap_or(std::cmp::Ordering::Equal)
}

fn f64_key(value: f64) -> u64 {
    if value == 0.0 { 0 } else { value.to_bits() }
}

pub fn enumerate_image_sources(
    room_input: &RoomState,
    source: [f64; 3],
    receiver: [f64; 3],
    options: &EnumerateOptions,
) -> Vec<ImageSource> {
    let room = room_input.normalized();
    let max_order = resolve_order(options.max_order, room.reflection_order);
    let max_time_sec = resolve_time(options.max_time_sec, room.max_reflection_time_ms / 1000.0);
    let sound_speed = resolve_time(options.sound_speed, speed_of_sound(room.temperature_c));

    let sx = clamp(source[0], 0.0, room.width);
    let sy = clamp(source[1], 0.0, room.depth);
    let sz = clamp(source[2], 0.0, room.height);
    let rx = clamp(receiver[0], 0.0, room.width);
    let ry = clamp(receiver[1], 0.0, room.depth);
    let rz = clamp(receiver[2], 0.0, room.height);

    let max_bounces = max_order;
    let mut candidates: Vec<ImageSource> = Vec::new();
    for ix in -max_bounces..=max_bounces {
        let order_x = ix.abs();
        let px = image_1d(sx, room.width, ix);
        for iy in -max_bounces..=max_bounces {
            let order_y = iy.abs();
            if order_x + order_y > max_order {
                continue;
            }
            let py = image_1d(sy, room.depth, iy);
            for iz in -max_bounces..=max_bounces {
                let order_z = iz.abs();
                let order = order_x + order_y + order_z;
                if order > max_order {
                    continue;
                }
                let pz = image_1d(sz, room.height, iz);
                let dx = rx - px;
                let dy = ry - py;
                let dz = rz - pz;
                let distance_m = (dx * dx + dy * dy + dz * dz).sqrt();
                if !distance_m.is_finite() {
                    continue;
                }
                if order > 0 && distance_m / sound_speed > max_time_sec {
                    continue;
                }
                let (left_hits, right_hits) = side_hits(ix);
                let (front_hits, back_hits) = side_hits(iy);
                let (floor_hits, ceiling_hits) = side_hits(iz);
                candidates.push(ImageSource {
                    order,
                    x: px,
                    y: py,
                    z: pz,
                    distance_m,
                    delay_ms: (distance_m / sound_speed) * 1000.0,
                    bounces_x: order_x,
                    bounces_y: order_y,
                    bounces_z: order_z,
                    hits_wall: order_x + order_y,
                    hits_left_wall: left_hits,
                    hits_right_wall: right_hits,
                    hits_front_wall: front_hits,
                    hits_back_wall: back_hits,
                    hits_floor: floor_hits,
                    hits_ceiling: ceiling_hits,
                });
            }
        }
    }

    candidates.sort_by(|a, b| {
        a.order.cmp(&b.order)
            .then_with(|| finite_cmp(a.delay_ms, b.delay_ms))
            .then_with(|| finite_cmp(a.x, b.x))
            .then_with(|| finite_cmp(a.y, b.y))
            .then_with(|| finite_cmp(a.z, b.z))
    });
    let mut seen: HashSet<(u64, u64, u64)> = HashSet::new();
    let mut results: Vec<ImageSource> = Vec::with_capacity(candidates.len());
    for candidate in candidates {
        let key = (f64_key(candidate.x), f64_key(candidate.y), f64_key(candidate.z));
        if seen.insert(key) {
            results.push(candidate);
        }
    }
    results.sort_by(|a, b| {
        finite_cmp(a.delay_ms, b.delay_ms)
            .then_with(|| a.order.cmp(&b.order))
            .then_with(|| finite_cmp(a.x, b.x))
            .then_with(|| finite_cmp(a.y, b.y))
            .then_with(|| finite_cmp(a.z, b.z))
    });
    results
}

#[derive(Clone, Debug)]
pub struct EarGeometry {
    pub left: [f64; 3],
    pub right: [f64; 3],
    pub facing_rad: f64,
    pub right_vec: [f64; 2],
}

pub fn ear_positions(room_input: &RoomState) -> EarGeometry {
    let room = room_input.normalized();
    let facing_deg = clamp(room.listener.facing_deg, -360.0, 720.0);
    let facing_rad = facing_deg * PI / 180.0;
    let right_vec = [facing_rad.cos(), facing_rad.sin()];
    let half_span = EAR_TO_EAR_M / 2.0;
    let cx = room.listener.x;
    let cy = room.listener.y;
    EarGeometry {
        left: [cx - right_vec[0] * half_span, cy - right_vec[1] * half_span, EAR_HEIGHT_M],
        right: [cx + right_vec[0] * half_span, cy + right_vec[1] * half_span, EAR_HEIGHT_M],
        facing_rad,
        right_vec,
    }
}

#[derive(Clone, Debug)]
pub struct OrderCount {
    pub order: i32,
    pub count: usize,
}

#[derive(Clone, Debug)]
pub struct SpeakerSummary {
    pub index: usize,
    pub direct_distance_m: f64,
    pub direct_delay_ms: f64,
    pub path_count: usize,
    pub reflection_count: usize,
    pub by_order: Vec<OrderCount>,
    pub nearest_reflection_ms: Option<f64>,
}

#[derive(Clone, Debug)]
pub struct EarSummary {
    pub path_count: usize,
    pub reflection_count: usize,
}

#[derive(Clone, Debug)]
pub struct ReflectionSummary {
    pub max_order: i32,
    pub max_time_sec: f64,
    pub total_paths: usize,
    pub total_reflections: usize,
    pub by_order: Vec<OrderCount>,
    pub speakers: Vec<SpeakerSummary>,
    pub ears_left: EarSummary,
    pub ears_right: EarSummary,
}

fn empty_order_counts(max_order: i32) -> Vec<OrderCount> {
    (1..=max_order).map(|order| OrderCount { order, count: 0 }).collect()
}

pub fn compute_reflection_summary(room_input: &RoomState, options: &EnumerateOptions) -> ReflectionSummary {
    let room = room_input.normalized();
    let max_order = resolve_order(options.max_order, room.reflection_order);
    let max_time_sec = resolve_time(options.max_time_sec, room.max_reflection_time_ms / 1000.0);
    let sound_speed = resolve_time(options.sound_speed, speed_of_sound(room.temperature_c));
    let enumerate_options = EnumerateOptions {
        max_order: Some(max_order),
        max_time_sec: Some(max_time_sec),
        sound_speed: Some(sound_speed),
    };
    let listener_center = [room.listener.x, room.listener.y, EAR_HEIGHT_M];
    let ears = ear_positions(&room);
    let mut total_by_order: HashMap<i32, usize> = HashMap::new();
    let mut speakers = Vec::new();
    let mut total_paths = 0usize;
    let mut total_reflections = 0usize;
    let sources = room.acoustic_sources();

    for (index, speaker) in sources.iter().enumerate() {
        let source = [speaker.x, speaker.y, speaker.z];
        let paths = enumerate_image_sources(&room, source, listener_center, &enumerate_options);
        let direct = paths.iter().find(|path| path.order == 0);
        let direct_distance_m = direct
            .map(|path| path.distance_m)
            .unwrap_or_else(|| {
                ((listener_center[0] - source[0]).powi(2)
                    + (listener_center[1] - source[1]).powi(2)
                    + (listener_center[2] - source[2]).powi(2))
                .sqrt()
            });
        let direct_delay_ms = direct
            .map(|path| path.delay_ms)
            .unwrap_or_else(|| (direct_distance_m / sound_speed) * 1000.0);
        let mut order_map: HashMap<i32, usize> = HashMap::new();
        for path in &paths {
            if path.order > 0 {
                *order_map.entry(path.order).or_insert(0) += 1;
            }
        }
        let by_order: Vec<OrderCount> = empty_order_counts(max_order)
            .into_iter()
            .map(|entry| {
                let count = *order_map.get(&entry.order).unwrap_or(&0);
                *total_by_order.entry(entry.order).or_insert(0) += count;
                OrderCount { order: entry.order, count }
            })
            .collect();
        let reflection_count = paths.iter().filter(|path| path.order > 0).count();
        let nearest_reflection_ms = paths.iter().find(|path| path.order > 0).map(|path| path.delay_ms);
        speakers.push(SpeakerSummary {
            index,
            direct_distance_m,
            direct_delay_ms,
            path_count: paths.len(),
            reflection_count,
            by_order,
            nearest_reflection_ms,
        });
        total_paths += paths.len();
        total_reflections += reflection_count;
    }

    let by_order = empty_order_counts(max_order)
        .into_iter()
        .map(|entry| OrderCount { order: entry.order, count: *total_by_order.get(&entry.order).unwrap_or(&0) })
        .collect();

    let ear_summary = |receiver: [f64; 3]| -> EarSummary {
        let mut path_count = 0usize;
        let mut reflection_count = 0usize;
        for speaker in &sources {
            let source = [speaker.x, speaker.y, speaker.z];
            let paths = enumerate_image_sources(&room, source, receiver, &enumerate_options);
            path_count += paths.len();
            reflection_count += paths.iter().filter(|path| path.order > 0).count();
        }
        EarSummary { path_count, reflection_count }
    };
    let ears_left = ear_summary(ears.left);
    let ears_right = ear_summary(ears.right);

    ReflectionSummary {
        max_order,
        max_time_sec,
        total_paths,
        total_reflections,
        by_order,
        speakers,
        ears_left,
        ears_right,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reflection_summary_includes_movable_woofers() {
        let mut room = RoomState::default();
        let baseline = compute_reflection_summary(&room, &EnumerateOptions::default());
        assert_eq!(baseline.speakers.len(), 2);
        assert!(room.add_woofer());
        assert!(room.add_woofer());
        let with_woofers = compute_reflection_summary(&room, &EnumerateOptions::default());
        assert_eq!(with_woofers.speakers.len(), 4);
        assert!(with_woofers.total_paths > baseline.total_paths);
        assert!(with_woofers.ears_left.path_count > baseline.ears_left.path_count);
    }

    #[test]
    fn image_sources_include_direct_and_higher_orders() {
        let room = RoomState::default();
        let source = [room.speakers[0].x, room.speakers[0].y, room.speakers[0].z];
        let receiver = [room.listener.x, room.listener.y, EAR_HEIGHT_M];
        let paths = enumerate_image_sources(
            &room,
            source,
            receiver,
            &EnumerateOptions { max_order: Some(2), max_time_sec: None, sound_speed: None },
        );
        assert!(!paths.is_empty());
        assert_eq!(paths[0].order, 0);
        assert!(paths.iter().all(|path| path.order <= 2));
        assert!(paths.iter().all(|path| path.distance_m.is_finite() && path.delay_ms.is_finite()));
    }

    #[test]
    fn reflection_summary_matches_ears() {
        let room = RoomState::default();
        let summary = compute_reflection_summary(&room, &EnumerateOptions::default());
        assert_eq!(summary.speakers.len(), 2);
        assert_eq!(summary.total_paths, summary.speakers.iter().map(|s| s.path_count).sum::<usize>());
        assert!(summary.ears_left.path_count > 0);
        assert!(summary.ears_right.path_count > 0);
    }
}
