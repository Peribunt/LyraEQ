//! 3D perspective room projection, view-frustum math, dimension handles and
//! hit testing. Pure math (no UI dependency).

use lyra_eq_backend::room_data::{clamp, source_label, RoomState, WallSide, EAR_HEIGHT_M};
use crate::ui_theme::{accent, accent_strong, selected, success, warning};
use std::f64::consts::PI;

pub const FOV_DEG: f64 = 44.0;
pub const HANDLE_HIT_RADIUS: f64 = 18.0;

#[derive(Clone, Debug, PartialEq)]
pub struct View3DState {
    pub camera_yaw_deg: f64,
    pub camera_pitch_deg: f64,
    pub zoom: f64,
    pub room_yaw_deg: f64,
    pub room_pitch_deg: f64,
    pub room_roll_deg: f64,
}

impl Default for View3DState {
    fn default() -> Self {
        View3DState {
            camera_yaw_deg: 35.0,
            camera_pitch_deg: 24.0,
            zoom: 1.0,
            room_yaw_deg: 0.0,
            room_pitch_deg: 0.0,
            room_roll_deg: 0.0,
        }
    }
}

pub fn wrap_degrees(value: f64, fallback: f64) -> f64 {
    if !value.is_finite() {
        return fallback;
    }
    let wrapped = ((value % 360.0) + 360.0) % 360.0;
    let rounded = (wrapped * 10.0).round() / 10.0;
    if rounded == 0.0 { 0.0 } else { rounded }
}

impl View3DState {
    pub fn normalized(&self) -> View3DState {
        View3DState {
            camera_yaw_deg: wrap_degrees(self.camera_yaw_deg, 35.0),
            camera_pitch_deg: if self.camera_pitch_deg.is_finite() {
                clamp(self.camera_pitch_deg, -80.0, 85.0)
            } else {
                24.0
            },
            zoom: if self.zoom.is_finite() { clamp(self.zoom, 0.45, 2.6) } else { 1.0 },
            room_yaw_deg: wrap_degrees(self.room_yaw_deg, 0.0),
            room_pitch_deg: wrap_degrees(self.room_pitch_deg, 0.0),
            room_roll_deg: wrap_degrees(self.room_roll_deg, 0.0),
        }
    }
}

pub type Vec3 = [f64; 3];

fn dot(a: Vec3, b: Vec3) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

fn cross(a: Vec3, b: Vec3) -> Vec3 {
    [
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    ]
}

fn normalize(v: Vec3) -> Vec3 {
    let length = (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt();
    if length <= 1e-9 {
        [1.0, 0.0, 0.0]
    } else {
        [v[0] / length, v[1] / length, v[2] / length]
    }
}

pub fn rotate_room_vector(x: f64, y: f64, z: f64, view: &View3DState) -> Vec3 {
    let roll = view.room_roll_deg.to_radians();
    let pitch = view.room_pitch_deg.to_radians();
    let yaw = view.room_yaw_deg.to_radians();
    let (cr, sr) = (roll.cos(), roll.sin());
    let (cp, sp) = (pitch.cos(), pitch.sin());
    let (cy, sy) = (yaw.cos(), yaw.sin());
    let x1 = x * cr + z * sr;
    let y1 = y;
    let z1 = -x * sr + z * cr;
    let x2 = x1;
    let y2 = y1 * cp - z1 * sp;
    let z2 = y1 * sp + z1 * cp;
    [
        x2 * cy - y2 * sy,
        x2 * sy + y2 * cy,
        z2,
    ]
}

pub fn room_point_to_world(room: &RoomState, view: &View3DState, x: f64, y: f64, z: f64) -> Vec3 {
    rotate_room_vector(
        x - room.width / 2.0,
        y - room.depth / 2.0,
        z - room.height / 2.0,
        view,
    )
}

#[derive(Clone, Debug)]
pub struct Camera3D {
    pub room: RoomState,
    pub view: View3DState,
    pub width: f64,
    pub height: f64,
    pub aspect: f64,
    pub fov_deg: f64,
    pub fov_rad: f64,
    pub radius: f64,
    pub distance: f64,
    pub eye: Vec3,
    pub forward: Vec3,
    pub right: Vec3,
    pub up: Vec3,
    pub near: f64,
}

fn create_camera(room: &RoomState, view: &View3DState, width: f64, height: f64) -> Camera3D {
    let aspect = width / height.max(1.0);
    let fov_rad = FOV_DEG * PI / 180.0;
    let radius = (0.5 * (room.width * room.width + room.depth * room.depth + room.height * room.height).sqrt()).max(0.1);
    let half_v = fov_rad / 2.0;
    let half_h = (half_v.tan() * aspect).atan();
    let fit_distance = radius / half_v.min(half_h).max(0.05).sin() * 1.06;
    let distance = (radius * 0.75).max(fit_distance / view.zoom);
    let az = view.camera_yaw_deg.to_radians();
    let el = view.camera_pitch_deg.to_radians();
    let eye = [
        distance * el.cos() * az.sin(),
        -distance * el.cos() * az.cos(),
        distance * el.sin(),
    ];
    let forward = normalize([-eye[0], -eye[1], -eye[2]]);
    let right = normalize(cross(forward, [0.0, 0.0, 1.0]));
    let up = normalize(cross(right, forward));
    Camera3D {
        room: room.clone(),
        view: view.clone(),
        width,
        height,
        aspect,
        fov_deg: FOV_DEG,
        fov_rad,
        radius,
        distance,
        eye,
        forward,
        right,
        up,
        near: (distance * 0.01).max(0.05),
    }
}

#[derive(Clone, Copy, Debug)]
pub struct ScreenPoint {
    pub x: f64,
    pub y: f64,
    pub depth: f64,
}

fn project_world_point(camera: &Camera3D, point: Vec3) -> Option<ScreenPoint> {
    let relative = [
        point[0] - camera.eye[0],
        point[1] - camera.eye[1],
        point[2] - camera.eye[2],
    ];
    let cx = dot(relative, camera.right);
    let cy = dot(relative, camera.up);
    let cz = dot(relative, camera.forward);
    if !(cz > camera.near) {
        return None;
    }
    let f = 1.0 / (camera.fov_rad / 2.0).tan();
    let ndc_x = (cx / cz) * f / camera.aspect;
    let ndc_y = (cy / cz) * f;
    Some(ScreenPoint {
        x: (ndc_x * 0.5 + 0.5) * camera.width,
        y: (0.5 - ndc_y * 0.5) * camera.height,
        depth: cz,
    })
}

fn project_local_point(camera: &Camera3D, x: f64, y: f64, z: f64) -> Option<ScreenPoint> {
    let world = room_point_to_world(&camera.room, &camera.view, x, y, z);
    project_world_point(camera, world)
}

pub fn box_corner(room: &RoomState, index: usize) -> [f64; 3] {
    [
        if index & 1 != 0 { room.width } else { 0.0 },
        if index & 2 != 0 { room.depth } else { 0.0 },
        if index & 4 != 0 { room.height } else { 0.0 },
    ]
}

const FACE_DEFS: [(usize, [usize; 4]); 6] = [
    (0, [0, 1, 3, 2]), // floor
    (1, [4, 5, 7, 6]), // ceiling
    (2, [0, 1, 5, 4]), // front
    (3, [2, 3, 7, 6]), // back
    (4, [0, 2, 6, 4]), // left
    (5, [1, 3, 7, 5]), // right
];

const EDGE_DEFS: [(usize, usize, bool); 12] = [
    (0, 1, true), (2, 3, false), (4, 5, true), (6, 7, false),
    (0, 2, false), (1, 3, false), (4, 6, false), (5, 7, false),
    (0, 4, true), (1, 5, true), (2, 6, false), (3, 7, false),
];

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Axis3D {
    Width,
    Depth,
    Height,
}

impl Axis3D {
    pub fn as_str(&self) -> &'static str {
        match self {
            Axis3D::Width => "width",
            Axis3D::Depth => "depth",
            Axis3D::Height => "height",
        }
    }

    pub fn label(&self) -> &'static str {
        match self {
            Axis3D::Width => "W",
            Axis3D::Depth => "D",
            Axis3D::Height => "H",
        }
    }

    pub fn color(&self) -> [u8; 3] {
        let color = match self {
            Axis3D::Width => accent(),
            Axis3D::Depth => selected(),
            Axis3D::Height => success(),
        };
        [color.r(), color.g(), color.b()]
    }

    pub fn dir(&self) -> Vec3 {
        match self {
            Axis3D::Width => [1.0, 0.0, 0.0],
            Axis3D::Depth => [0.0, 1.0, 0.0],
            Axis3D::Height => [0.0, 0.0, 1.0],
        }
    }

    pub fn local_point(&self, room: &RoomState) -> Vec3 {
        match self {
            Axis3D::Width => [room.width, room.depth / 2.0, 0.0],
            Axis3D::Depth => [room.width / 2.0, room.depth, 0.0],
            Axis3D::Height => [room.width / 2.0, room.depth / 2.0, room.height],
        }
    }

    pub fn value(&self, room: &RoomState) -> f64 {
        match self {
            Axis3D::Width => room.width,
            Axis3D::Depth => room.depth,
            Axis3D::Height => room.height,
        }
    }

    pub fn from_str(value: &str) -> Option<Axis3D> {
        match value {
            "width" => Some(Axis3D::Width),
            "depth" => Some(Axis3D::Depth),
            "height" => Some(Axis3D::Height),
            _ => None,
        }
    }
}

pub const ALL_AXES: [Axis3D; 3] = [Axis3D::Width, Axis3D::Depth, Axis3D::Height];

#[derive(Clone, Debug)]
pub struct Face3D {
    pub name: &'static str,
    pub kind: usize,
    pub points: Vec<ScreenPoint>,
    pub avg_depth: f64,
}

#[derive(Clone, Debug)]
pub struct Edge3D {
    pub a: ScreenPoint,
    pub b: ScreenPoint,
    pub front: bool,
}

#[derive(Clone, Debug)]
pub struct GridSegment3D {
    pub a: ScreenPoint,
    pub b: ScreenPoint,
}

#[derive(Clone, Debug)]
pub struct Speaker3D {
    pub index: usize,
    pub label: String,
    pub color: [u8; 3],
    pub base: ScreenPoint,
    pub top: ScreenPoint,
    pub radius: f64,
}

#[derive(Clone, Debug)]
pub struct Listener3D {
    pub head: ScreenPoint,
    pub tip: Option<ScreenPoint>,
    pub radius: f64,
}

#[derive(Clone, Debug)]
pub struct Handle3D {
    pub axis: Axis3D,
    pub label: &'static str,
    pub color: [u8; 3],
    pub value: f64,
    pub x: f64,
    pub y: f64,
    pub depth: f64,
    pub line_a: Option<ScreenPoint>,
    pub line_b: Option<ScreenPoint>,
}

pub struct Scene3D {
    pub camera: Camera3D,
    pub faces: Vec<Face3D>,
    pub edges: Vec<Edge3D>,
    pub grid: Vec<GridSegment3D>,
    pub speakers: Vec<Speaker3D>,
    pub listener: Option<Listener3D>,
    pub handles: Vec<Handle3D>,
}

fn perspective_pixels_per_meter(camera: &Camera3D, depth: f64) -> f64 {
    (camera.height * 0.5) / ((camera.fov_rad / 2.0).tan() * depth.max(0.001))
}

fn choose_grid_step(max_dimension: f64) -> f64 {
    const STEPS: [f64; 5] = [0.25, 0.5, 1.0, 2.0, 5.0];
    for step in STEPS {
        if max_dimension / step <= 16.0 {
            return step;
        }
    }
    *STEPS.last().unwrap()
}

pub fn build_scene_3d(room_input: &RoomState, view_input: &View3DState, css_width: f64, css_height: f64) -> Scene3D {
    let room = room_input.normalized();
    let view = view_input.normalized();
    let width = css_width.max(1.0);
    let height = css_height.max(1.0);
    let camera = create_camera(&room, &view, width, height);
    let mut corners: [Option<ScreenPoint>; 8] = [None; 8];
    for index in 0..8 {
        let local = box_corner(&room, index);
        corners[index] = project_local_point(&camera, local[0], local[1], local[2]);
    }
    let mut faces = Vec::new();
    if corners.iter().all(|point| point.is_some()) {
        for (kind, indices) in FACE_DEFS {
            let points: Vec<ScreenPoint> = indices.iter().map(|index| corners[*index].unwrap()).collect();
            let avg_depth = points.iter().map(|p| p.depth).sum::<f64>() / points.len() as f64;
            let name = match kind {
                0 => "floor",
                1 => "ceiling",
                2 => "front",
                3 => "back",
                4 => "left",
                _ => "right",
            };
            faces.push(Face3D { name, kind, points, avg_depth });
        }
    }
    let mut edges = Vec::new();
    for (a_index, b_index, front) in EDGE_DEFS {
        if let (Some(a), Some(b)) = (corners[a_index], corners[b_index]) {
            edges.push(Edge3D { a, b, front });
        }
    }
    let mut grid = Vec::new();
    let step = choose_grid_step(room.width.max(room.depth));
    let mut x = step;
    while x < room.width - 1e-6 && grid.len() < 64 {
        if let (Some(a), Some(b)) = (
            project_local_point(&camera, x, 0.0, 0.0),
            project_local_point(&camera, x, room.depth, 0.0),
        ) {
            grid.push(GridSegment3D { a, b });
        }
        x += step;
    }
    let mut y = step;
    while y < room.depth - 1e-6 && grid.len() < 128 {
        if let (Some(a), Some(b)) = (
            project_local_point(&camera, 0.0, y, 0.0),
            project_local_point(&camera, room.width, y, 0.0),
        ) {
            grid.push(GridSegment3D { a, b });
        }
        y += step;
    }
    let speaker_a = accent_strong();
    let speaker_b = selected();
    let woofer_color = warning();
    let sources = room.all_sources();
    let mut speakers = Vec::new();
    for (index, speaker) in sources.iter().enumerate() {
        let color = if index == 0 {
            speaker_a
        } else if index == 1 {
            speaker_b
        } else {
            woofer_color
        };
        let base = project_local_point(&camera, speaker.x, speaker.y, 0.0);
        let top = project_local_point(&camera, speaker.x, speaker.y, speaker.z);
        if let (Some(base), Some(top)) = (base, top) {
            let radius = (0.16 * perspective_pixels_per_meter(&camera, top.depth)).clamp(5.0, 15.0);
            speakers.push(Speaker3D {
                index,
                label: source_label(index),
                color: [color.r(), color.g(), color.b()],
                base,
                top,
                radius,
            });
        }
    }
    let listener_local = &room.listener;
    let listener_head = project_local_point(&camera, listener_local.x, listener_local.y, EAR_HEIGHT_M);
    let listener = listener_head.map(|head| {
        let facing_rad = listener_local.facing_deg.to_radians();
        let dx = facing_rad.sin();
        let dy = -facing_rad.cos();
        let tip = project_local_point(
            &camera,
            listener_local.x + dx * 0.55,
            listener_local.y + dy * 0.55,
            EAR_HEIGHT_M,
        );
        let radius = (0.105 * perspective_pixels_per_meter(&camera, head.depth)).clamp(5.0, 14.0);
        Listener3D { head, tip, radius }
    });
    let mut handles = Vec::new();
    for axis in ALL_AXES {
        let local = axis.local_point(&room);
        let screen = project_local_point(&camera, local[0], local[1], local[2]);
        if let Some(screen) = screen {
            let dir = axis.dir();
            let ad = room_point_to_world(
                &room,
                &view,
                local[0] - dir[0] * 0.35,
                local[1] - dir[1] * 0.35,
                local[2] - dir[2] * 0.35,
            );
            let bd = room_point_to_world(
                &room,
                &view,
                local[0] + dir[0] * 0.35,
                local[1] + dir[1] * 0.35,
                local[2] + dir[2] * 0.35,
            );
            handles.push(Handle3D {
                axis,
                label: axis.label(),
                color: axis.color(),
                value: axis.value(&room),
                x: screen.x,
                y: screen.y,
                depth: screen.depth,
                line_a: project_world_point(&camera, ad),
                line_b: project_world_point(&camera, bd),
            });
        }
    }
    Scene3D { camera, faces, edges, grid, speakers, listener, handles }
}

pub enum Hit3D {
    Handle(Axis3D),
    Speaker(usize),
    Background,
}

fn point_in_polygon(px: f64, py: f64, points: &[ScreenPoint]) -> bool {
    if points.len() < 3 {
        return false;
    }
    let mut inside = false;
    let mut previous = points.len() - 1;
    for index in 0..points.len() {
        let a = points[index];
        let b = points[previous];
        if (a.y > py) != (b.y > py) {
            let x = (b.x - a.x) * (py - a.y) / (b.y - a.y) + a.x;
            if px < x {
                inside = !inside;
            }
        }
        previous = index;
    }
    inside
}

pub fn hit_test_wall_3d(
    px: f64,
    py: f64,
    css_width: f64,
    css_height: f64,
    room: &RoomState,
    view: &View3DState,
) -> Option<WallSide> {
    if !px.is_finite() || !py.is_finite() {
        return None;
    }
    let scene = build_scene_3d(room, view, css_width, css_height);
    let mut best: Option<(WallSide, f64)> = None;
    for face in &scene.faces {
        let wall = match face.kind {
            2 => WallSide::Front,
            3 => WallSide::Back,
            4 => WallSide::Left,
            5 => WallSide::Right,
            _ => continue,
        };
        if !point_in_polygon(px, py, &face.points) {
            continue;
        }
        if best.map(|(_, depth)| face.avg_depth < depth).unwrap_or(true) {
            best = Some((wall, face.avg_depth));
        }
    }
    best.map(|(wall, _)| wall)
}

pub fn hit_test_room_3d(
    px: f64,
    py: f64,
    css_width: f64,
    css_height: f64,
    room: &RoomState,
    view: &View3DState,
) -> Hit3D {
    let scene = build_scene_3d(room, view, css_width, css_height);
    let radius_sq = HANDLE_HIT_RADIUS * HANDLE_HIT_RADIUS;
    let mut best: Option<(Axis3D, f64)> = None;
    for handle in &scene.handles {
        let dx = px - handle.x;
        let dy = py - handle.y;
        let dist_sq = dx * dx + dy * dy;
        if dist_sq <= radius_sq && best.map(|(_, d)| dist_sq < d).unwrap_or(true) {
            best = Some((handle.axis, dist_sq));
        }
    }
    if let Some((axis, _)) = best {
        return Hit3D::Handle(axis);
    }
    let mut best_speaker: Option<(usize, f64)> = None;
    for speaker in &scene.speakers {
        let radius = (speaker.radius + 6.0).max(14.0);
        let dx = px - speaker.top.x;
        let dy = py - speaker.top.y;
        let dist_sq = dx * dx + dy * dy;
        if dist_sq <= radius * radius && best_speaker.map(|(_, d)| dist_sq < d).unwrap_or(true) {
            best_speaker = Some((speaker.index, dist_sq));
        }
    }
    match best_speaker {
        Some((index, _)) => Hit3D::Speaker(index),
        None => Hit3D::Background,
    }
}

/// Screen-space vector for a one-metre vertical move of a speaker icon.
pub fn get_speaker_height_drag_vector(
    speaker_index: usize,
    room_input: &RoomState,
    view_input: &View3DState,
    css_width: f64,
    css_height: f64,
) -> (f64, f64) {
    let room = room_input.normalized();
    let view = view_input.normalized();
    let Some(speaker) = room.source(speaker_index) else {
        return (0.0, 0.0);
    };
    let camera = create_camera(&room, &view, css_width.max(1.0), css_height.max(1.0));
    let world = room_point_to_world(&room, &view, speaker.x, speaker.y, speaker.z);
    let up = rotate_room_vector(0.0, 0.0, 1.0, &view);
    let moved = [world[0] + up[0], world[1] + up[1], world[2] + up[2]];
    match (project_world_point(&camera, world), project_world_point(&camera, moved)) {
        (Some(a), Some(b)) => (b.x - a.x, b.y - a.y),
        _ => (0.0, 0.0),
    }
}

/// Screen-space vector for one metre of dimension change. The room is centred
/// in view, so moving-wall handles shift by 0.5 m per metre of dimension change.
pub fn get_dimension_drag_vector(
    axis: Axis3D,
    room_input: &RoomState,
    view_input: &View3DState,
    css_width: f64,
    css_height: f64,
) -> (f64, f64) {
    let room = room_input.normalized();
    let view = view_input.normalized();
    let camera = create_camera(&room, &view, css_width.max(1.0), css_height.max(1.0));
    let local = axis.local_point(&room);
    let world = room_point_to_world(&room, &view, local[0], local[1], local[2]);
    let dir = rotate_room_vector(axis.dir()[0], axis.dir()[1], axis.dir()[2], &view);
    let moved = [world[0] + dir[0] * 0.5, world[1] + dir[1] * 0.5, world[2] + dir[2] * 0.5];
    match (project_world_point(&camera, world), project_world_point(&camera, moved)) {
        (Some(a), Some(b)) => (b.x - a.x, b.y - a.y),
        _ => (0.0, 0.0),
    }
}

pub fn project_room_corner_xy(room: &RoomState, view: &View3DState, index: usize) -> [f64; 3] {
    let local = box_corner(room, index);
    room_point_to_world(room, view, local[0], local[1], local[2])
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn view_state_normalizes() {
        let state = View3DState {
            camera_yaw_deg: 725.0,
            camera_pitch_deg: 200.0,
            zoom: 99.0,
            room_yaw_deg: -90.0,
            room_pitch_deg: 450.0,
            room_roll_deg: 45.0,
        }
        .normalized();
        assert_eq!(state.camera_yaw_deg, 5.0);
        assert_eq!(state.camera_pitch_deg, 85.0);
        assert_eq!(state.zoom, 2.6);
        assert_eq!(state.room_yaw_deg, 270.0);
        assert_eq!(state.room_pitch_deg, 90.0);
        assert_eq!(state.room_roll_deg, 45.0);
    }

    #[test]
    fn speakers_hit_and_have_vertical_drag_vectors() {
        let room = RoomState::default();
        let view = View3DState::default();
        let scene = build_scene_3d(&room, &view, 640.0, 360.0);
        assert_eq!(scene.speakers.len(), 2);
        for speaker in &scene.speakers {
            match hit_test_room_3d(speaker.top.x, speaker.top.y, 640.0, 360.0, &room, &view) {
                Hit3D::Speaker(index) => assert_eq!(index, speaker.index),
                _ => panic!("expected speaker hit"),
            }
            let (dx, dy) = get_speaker_height_drag_vector(speaker.index, &room, &view, 640.0, 360.0);
            assert!(dx.is_finite() && dy.is_finite());
            assert!((dx * dx + dy * dy).sqrt() > 0.5);
        }
    }

    #[test]
    fn woofers_render_and_drag_in_3d_scene() {
        let mut room = RoomState::default();
        assert!(room.add_woofer());
        let view = View3DState::default();
        let scene = build_scene_3d(&room, &view, 640.0, 360.0);
        assert_eq!(scene.speakers.len(), 3);
        let woofer = scene.speakers.iter().find(|speaker| speaker.index == 2).unwrap();
        assert_eq!(woofer.label, "WF");
        match hit_test_room_3d(woofer.top.x, woofer.top.y, 640.0, 360.0, &room, &view) {
            Hit3D::Speaker(index) => assert_eq!(index, 2),
            _ => panic!("expected woofer hit"),
        }
        let (dx, dy) = get_speaker_height_drag_vector(2, &room, &view, 640.0, 360.0);
        assert!(dx.is_finite() && dy.is_finite());
        assert!((dx * dx + dy * dy).sqrt() > 0.5);
    }

    #[test]
    fn wall_hit_test_detects_projected_wall_surfaces() {
        let room = RoomState::default();
        let view = View3DState::default();
        let scene = build_scene_3d(&room, &view, 640.0, 360.0);
        let mut wall_faces = 0;
        for face in &scene.faces {
            if face.kind < 2 || face.kind > 5 {
                continue;
            }
            wall_faces += 1;
            let cx = face.points.iter().map(|point| point.x).sum::<f64>() / face.points.len() as f64;
            let cy = face.points.iter().map(|point| point.y).sum::<f64>() / face.points.len() as f64;
            assert!(hit_test_wall_3d(cx, cy, 640.0, 360.0, &room, &view).is_some());
        }
        assert_eq!(wall_faces, 4);
    }

    #[test]
    fn handles_project_and_hit_with_finite_drag_vectors() {
        let room = RoomState { width: 7.0, depth: 5.5, height: 3.0, ..RoomState::default() };
        let views = [
            View3DState::default(),
            View3DState {
                camera_yaw_deg: 200.0,
                camera_pitch_deg: -40.0,
                zoom: 1.8,
                room_yaw_deg: 45.0,
                room_pitch_deg: 30.0,
                room_roll_deg: 70.0,
            },
        ];
        for view in views {
            let scene = build_scene_3d(&room, &view, 640.0, 360.0);
            assert_eq!(scene.faces.len(), 6);
            assert!(scene.edges.len() >= 12);
            assert!(scene.camera.distance > scene.camera.radius);
            assert_eq!(scene.handles.len(), 3);
            for handle in &scene.handles {
                match hit_test_room_3d(handle.x, handle.y, 640.0, 360.0, &room, &view) {
                    Hit3D::Handle(axis) => assert_eq!(axis, handle.axis),
                    Hit3D::Speaker(_) => panic!("expected handle hit, got speaker"),
                    Hit3D::Background => panic!("expected handle hit"),
                }
                let (dx, dy) = get_dimension_drag_vector(handle.axis, &room, &view, 640.0, 360.0);
                assert!(dx.is_finite() && dy.is_finite());
                assert!((dx * dx + dy * dy).sqrt() > 0.5);
            }
        }
    }
}
