//! Top-down room plan layout, canvas<->room transforms and drag hit testing.
//! Pure top-down room math (drawing lives in room_ui.rs).

use lyra_eq_backend::room_data::{RoomState, WallSide, EAR_TO_EAR_M};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum EdgeSide {
    Left,
    Right,
    Top,
    Bottom,
}

#[derive(Clone, Copy, Debug)]
pub struct Stage {
    pub scale_px_per_m: f64,
    pub origin_x: f64,
    pub origin_y: f64,
}

#[derive(Clone, Copy, Debug)]
pub struct RectD {
    pub x: f64,
    pub y: f64,
    pub w: f64,
    pub h: f64,
}

#[derive(Clone, Debug)]
pub struct TopDownLayout {
    pub room: RoomState,
    pub width: f64,
    pub height: f64,
    pub room_rect: RectD,
    pub scale_px_per_m: f64,
}

fn clamp(value: f64, min: f64, max: f64) -> f64 {
    if !value.is_finite() { min } else { value.min(max).max(min) }
}

pub fn create_top_down_layout(
    css_width: f64,
    css_height: f64,
    room_input: &RoomState,
    fixed_stage: Option<Stage>,
) -> TopDownLayout {
    let room = room_input.normalized();
    let width = if css_width.is_finite() && css_width > 0.0 { css_width } else { 0.0 };
    let height = if css_height.is_finite() && css_height > 0.0 { css_height } else { 0.0 };
    let font_size = clamp(width.min(height) * 0.032, 9.0, 12.0);
    if let Some(stage) = fixed_stage {
        if stage.scale_px_per_m > 0.0 && stage.origin_x.is_finite() && stage.origin_y.is_finite() {
            return TopDownLayout {
                room: room.clone(),
                width,
                height,
                room_rect: RectD {
                    x: stage.origin_x,
                    y: stage.origin_y,
                    w: room.width * stage.scale_px_per_m,
                    h: room.depth * stage.scale_px_per_m,
                },
                scale_px_per_m: stage.scale_px_per_m,
            };
        }
    }
    let margin_x = clamp(width * 0.075, font_size + 10.0, 48.0).min(width * 0.22);
    let margin_top = clamp(height * 0.085, font_size + 11.0, 40.0).min(height * 0.2);
    let margin_bottom = clamp(height * 0.055, font_size + 8.0, 26.0).min(height * 0.18);
    let available_width = (width - margin_x * 2.0).max(0.0);
    let available_height = (height - margin_top - margin_bottom).max(0.0);
    let raw_scale = (available_width / room.width).min(available_height / room.depth);
    let scale_px_per_m = if raw_scale.is_finite() && raw_scale > 0.0 { raw_scale } else { 0.0 };
    let room_w = room.width * scale_px_per_m;
    let room_h = room.depth * scale_px_per_m;
    let rect_x = margin_x + (available_width - room_w) / 2.0;
    let rect_y = margin_top + (available_height - room_h) / 2.0;
    TopDownLayout {
        room,
        width,
        height,
        room_rect: RectD { x: rect_x, y: rect_y, w: room_w, h: room_h },
        scale_px_per_m,
    }
}

pub fn room_to_canvas(layout: &TopDownLayout, x: f64, y: f64) -> (f64, f64) {
    (
        layout.room_rect.x + x * layout.scale_px_per_m,
        layout.room_rect.y + y * layout.scale_px_per_m,
    )
}

pub fn canvas_to_room(layout: &TopDownLayout, px: f64, py: f64) -> (f64, f64) {
    if !(layout.room_rect.w > 0.0) || !(layout.room_rect.h > 0.0) {
        return (0.0, 0.0);
    }
    let nx = clamp((px - layout.room_rect.x) / layout.room_rect.w, 0.0, 1.0);
    let ny = clamp((py - layout.room_rect.y) / layout.room_rect.h, 0.0, 1.0);
    (nx * layout.room.width, ny * layout.room.depth)
}

pub fn canvas_to_room_unclamped(layout: &TopDownLayout, px: f64, py: f64) -> (f64, f64) {
    if !(layout.room_rect.w > 0.0) || !(layout.room_rect.h > 0.0) || !(layout.scale_px_per_m > 0.0) {
        return (0.0, 0.0);
    }
    (
        (px - layout.room_rect.x) / layout.scale_px_per_m,
        (py - layout.room_rect.y) / layout.scale_px_per_m,
    )
}

pub enum HitTopDown {
    Listener,
    Speaker(usize),
    Woofer(usize),
    RoomResize(Vec<EdgeSide>),
    None,
}

fn speaker_icon_radius(layout: &TopDownLayout) -> f64 {
    clamp(layout.room_rect.w.min(layout.room_rect.h) * 0.045, 7.0, 15.0)
}

fn listener_head_radius(layout: &TopDownLayout) -> f64 {
    clamp(EAR_TO_EAR_M * 0.5 * layout.scale_px_per_m * 1.5, 7.0, 18.0)
}

fn hit_radius(layout: &TopDownLayout) -> f64 {
    clamp(speaker_icon_radius(layout).max(listener_head_radius(layout)) + 8.0, 12.0, 26.0)
}

pub fn hit_test_top_down(
    px: f64,
    py: f64,
    css_width: f64,
    css_height: f64,
    room_input: &RoomState,
    fixed_stage: Option<Stage>,
) -> HitTopDown {
    let layout = create_top_down_layout(css_width, css_height, room_input, fixed_stage);
    if !(css_width > 0.0) || !(css_height > 0.0) {
        return HitTopDown::None;
    }
    if !(layout.room_rect.w > 0.0) || !(layout.room_rect.h > 0.0) {
        return HitTopDown::None;
    }
    if !px.is_finite() || !py.is_finite() {
        return HitTopDown::None;
    }
    let radius = hit_radius(&layout);
    let radius_sq = radius * radius;
    #[derive(Clone, Copy)]
    enum Target {
        Listener,
        Speaker(usize),
        Woofer(usize),
    }
    let mut best: Option<(Target, f64)> = None;
    let mut consider = |target: Target, point: (f64, f64), distance_sq: &mut f64| {
        let dx = px - point.0;
        let dy = py - point.1;
        let d = dx * dx + dy * dy;
        if d <= radius_sq && (best.is_none() || d < *distance_sq) {
            best = Some((target, d));
            *distance_sq = d;
        }
    };
    let mut best_distance = f64::INFINITY;
    let listener_point = room_to_canvas(&layout, layout.room.listener.x, layout.room.listener.y);
    consider(Target::Listener, listener_point, &mut best_distance);
    for (index, speaker) in layout.room.speakers.iter().enumerate() {
        let point = room_to_canvas(&layout, speaker.x, speaker.y);
        consider(Target::Speaker(index), point, &mut best_distance);
    }
    for (index, woofer) in layout.room.woofers.iter().enumerate() {
        let point = room_to_canvas(&layout, woofer.x, woofer.y);
        consider(Target::Woofer(index), point, &mut best_distance);
    }
    if let Some((target, _)) = best {
        return match target {
            Target::Listener => HitTopDown::Listener,
            Target::Speaker(index) => HitTopDown::Speaker(index),
            Target::Woofer(index) => HitTopDown::Woofer(index),
        };
    }

    let rect = layout.room_rect;
    let right = rect.x + rect.w;
    let bottom = rect.y + rect.h;
    let corner_slop = 12.0;
    let edge_slop = 8.0;
    let near_left = (px - rect.x).abs() <= corner_slop;
    let near_right = (px - right).abs() <= corner_slop;
    let near_top = (py - rect.y).abs() <= corner_slop;
    let near_bottom = (py - bottom).abs() <= corner_slop;
    let mut edges = Vec::new();
    if (near_left && near_top) || (near_right && near_top) || (near_left && near_bottom) || (near_right && near_bottom) {
        if near_left { edges.push(EdgeSide::Left); }
        if near_right { edges.push(EdgeSide::Right); }
        if near_top { edges.push(EdgeSide::Top); }
        if near_bottom { edges.push(EdgeSide::Bottom); }
    } else {
        let within_x = px >= rect.x - edge_slop && px <= right + edge_slop;
        let within_y = py >= rect.y - edge_slop && py <= bottom + edge_slop;
        if within_y && (px - rect.x).abs() <= edge_slop {
            edges.push(EdgeSide::Left);
        } else if within_y && (px - right).abs() <= edge_slop {
            edges.push(EdgeSide::Right);
        }
        if within_x && (py - rect.y).abs() <= edge_slop {
            edges.push(EdgeSide::Top);
        } else if within_x && (py - bottom).abs() <= edge_slop {
            edges.push(EdgeSide::Bottom);
        }
    }
    if !edges.is_empty() {
        return HitTopDown::RoomResize(edges);
    }
    HitTopDown::None
}

pub fn hit_test_wall_top_down(
    px: f64,
    py: f64,
    css_width: f64,
    css_height: f64,
    room_input: &RoomState,
    fixed_stage: Option<Stage>,
) -> Option<WallSide> {
    let layout = create_top_down_layout(css_width, css_height, room_input, fixed_stage);
    let rect = layout.room_rect;
    if !(rect.w > 0.0) || !(rect.h > 0.0) || !px.is_finite() || !py.is_finite() {
        return None;
    }
    let tolerance = 14.0;
    let right = rect.x + rect.w;
    let bottom = rect.y + rect.h;
    if px < rect.x - tolerance || px > right + tolerance || py < rect.y - tolerance || py > bottom + tolerance {
        return None;
    }
    let mut best: Option<(WallSide, f64)> = None;
    let mut consider = |wall: WallSide, distance: f64| {
        if distance <= tolerance && best.map(|(_, current)| distance < current).unwrap_or(true) {
            best = Some((wall, distance));
        }
    };
    consider(WallSide::Left, (px - rect.x).abs());
    consider(WallSide::Right, (px - right).abs());
    consider(WallSide::Front, (py - rect.y).abs());
    consider(WallSide::Back, (py - bottom).abs());
    best.map(|(wall, _)| wall)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn wall_hit_test_identifies_each_side() {
        let room = RoomState::default();
        let layout = create_top_down_layout(640.0, 340.0, &room, None);
        let rect = layout.room_rect;
        assert_eq!(
            hit_test_wall_top_down(rect.x + rect.w * 0.5, rect.y, 640.0, 340.0, &room, None),
            Some(WallSide::Front)
        );
        assert_eq!(
            hit_test_wall_top_down(rect.x + rect.w * 0.5, rect.y + rect.h, 640.0, 340.0, &room, None),
            Some(WallSide::Back)
        );
        assert_eq!(
            hit_test_wall_top_down(rect.x, rect.y + rect.h * 0.5, 640.0, 340.0, &room, None),
            Some(WallSide::Left)
        );
        assert_eq!(
            hit_test_wall_top_down(rect.x + rect.w, rect.y + rect.h * 0.5, 640.0, 340.0, &room, None),
            Some(WallSide::Right)
        );
        assert_eq!(
            hit_test_wall_top_down(rect.x + rect.w * 0.5, rect.y + rect.h * 0.5, 640.0, 340.0, &room, None),
            None
        );
    }

    #[test]
    fn hit_test_exposes_edges_corners_and_icons() {
        let room = RoomState { width: 5.0, depth: 4.0, ..RoomState::default() };
        let layout = create_top_down_layout(640.0, 340.0, &room, None);
        let rect = layout.room_rect;
        let right_hit = hit_test_top_down(rect.x + rect.w, rect.y + rect.h * 0.4, 640.0, 340.0, &room, None);
        match right_hit {
            HitTopDown::RoomResize(edges) => assert_eq!(edges, vec![EdgeSide::Right]),
            _ => panic!("expected right edge resize"),
        }
        let corner = hit_test_top_down(rect.x, rect.y, 640.0, 340.0, &room, None);
        match corner {
            HitTopDown::RoomResize(edges) => assert!(edges.contains(&EdgeSide::Left) && edges.contains(&EdgeSide::Top)),
            _ => panic!("expected top-left corner resize"),
        }
        let speaker = room_to_canvas(&layout, room.speakers[0].x, room.speakers[0].y);
        match hit_test_top_down(speaker.0, speaker.1, 640.0, 340.0, &room, None) {
            HitTopDown::Speaker(index) => assert_eq!(index, 0),
            _ => panic!("expected speaker hit"),
        }
        let listener = room_to_canvas(&layout, room.listener.x, room.listener.y);
        match hit_test_top_down(listener.0, listener.1, 640.0, 340.0, &room, None) {
            HitTopDown::Listener => {}
            _ => panic!("expected listener hit"),
        }
        let mut with_woofer = room.clone();
        assert!(with_woofer.add_woofer());
        let woofer_layout = create_top_down_layout(640.0, 340.0, &with_woofer, None);
        let woofer = with_woofer.woofers[0].clone();
        let point = room_to_canvas(&woofer_layout, woofer.x, woofer.y);
        match hit_test_top_down(point.0, point.1, 640.0, 340.0, &with_woofer, None) {
            HitTopDown::Woofer(index) => assert_eq!(index, 0),
            _ => panic!("expected woofer hit"),
        }
    }
}
