/*
 * Equalizer APO Studio room simulator 3D view helpers.
 * Pure perspective projection, scene construction, 2D-canvas rendering and
 * hit-testing in CSS pixel coordinates; the caller owns any DPR transform.
 */

import {
  EAR_HEIGHT_M,
  SPEAKER_HEIGHT_M,
  normalizeRoomState
} from './room-data.mjs';

const PI = Math.PI;
const DEG = PI / 180;
const TAU = PI * 2;
const FOV_DEG = 44;
const FONT_STACK = '"Segoe UI", system-ui, sans-serif';
const HANDLE_HIT_RADIUS = 18;
const GRID_STEPS = [0.25, 0.5, 1, 2, 5];

const COLORS = Object.freeze({
  background: '#080d12',
  floor: 'rgba(13, 27, 38, 0.9)',
  ceiling: 'rgba(20, 34, 48, 0.12)',
  wall: 'rgba(24, 40, 55, 0.2)',
  front: 'rgba(103, 232, 249, 0.08)',
  edge: '#3f566a',
  edgeFront: 'rgba(103, 232, 249, 0.62)',
  grid: 'rgba(74, 100, 126, 0.34)',
  text: '#c7d5e3',
  muted: '#8fa1b3',
  listener: '#e6edf5',
  listenerFill: '#16232f',
  ear: '#b8c7d8',
  handleWidth: '#38bdf8',
  handleDepth: '#fbbf24',
  handleHeight: '#34d399'
});

const SPEAKERS = Object.freeze([
  Object.freeze({ label: 'A', color: '#22d3ee', rgb: [34, 211, 238] }),
  Object.freeze({ label: 'B', color: '#fbbf24', rgb: [251, 191, 36] })
]);

const AXIS_DEFS = Object.freeze({
  width: Object.freeze({
    axis: 'width',
    label: 'W',
    color: COLORS.handleWidth,
    dir: Object.freeze({ x: 1, y: 0, z: 0 }),
    localPoint: (room) => ({ x: room.width, y: room.depth / 2, z: 0 }),
    value: (room) => room.width
  }),
  depth: Object.freeze({
    axis: 'depth',
    label: 'D',
    color: COLORS.handleDepth,
    dir: Object.freeze({ x: 0, y: 1, z: 0 }),
    localPoint: (room) => ({ x: room.width / 2, y: room.depth, z: 0 }),
    value: (room) => room.depth
  }),
  height: Object.freeze({
    axis: 'height',
    label: 'H',
    color: COLORS.handleHeight,
    dir: Object.freeze({ x: 0, y: 0, z: 1 }),
    localPoint: (room) => ({ x: room.width / 2, y: room.depth / 2, z: room.height }),
    value: (room) => room.height
  })
});

const FACE_DEFS = Object.freeze([
  Object.freeze({ name: 'floor', kind: 'floor', indices: [0, 1, 3, 2] }),
  Object.freeze({ name: 'ceiling', kind: 'ceiling', indices: [4, 5, 7, 6] }),
  Object.freeze({ name: 'front', kind: 'front', indices: [0, 1, 5, 4] }),
  Object.freeze({ name: 'back', kind: 'wall', indices: [2, 3, 7, 6] }),
  Object.freeze({ name: 'left', kind: 'wall', indices: [0, 2, 6, 4] }),
  Object.freeze({ name: 'right', kind: 'wall', indices: [1, 3, 7, 5] })
]);

const EDGE_DEFS = Object.freeze([
  Object.freeze({ a: 0, b: 1, front: true }),
  Object.freeze({ a: 2, b: 3, front: false }),
  Object.freeze({ a: 4, b: 5, front: true }),
  Object.freeze({ a: 6, b: 7, front: false }),
  Object.freeze({ a: 0, b: 2, front: false }),
  Object.freeze({ a: 1, b: 3, front: false }),
  Object.freeze({ a: 4, b: 6, front: false }),
  Object.freeze({ a: 5, b: 7, front: false }),
  Object.freeze({ a: 0, b: 4, front: true }),
  Object.freeze({ a: 1, b: 5, front: true }),
  Object.freeze({ a: 2, b: 6, front: false }),
  Object.freeze({ a: 3, b: 7, front: false })
]);

export const DEFAULT_VIEW3D_STATE = Object.freeze({
  cameraYawDeg: 35,
  cameraPitchDeg: 24,
  zoom: 1,
  roomYawDeg: 0,
  roomPitchDeg: 0,
  roomRollDeg: 0
});

function toFinite(value, fallback = 0) {
  const number = Number(value);
  return Number.isFinite(number) ? number : fallback;
}

function clamp(value, min, max) {
  return Math.min(max, Math.max(min, value));
}

function rgba(rgb, alpha) {
  return `rgba(${rgb[0]}, ${rgb[1]}, ${rgb[2]}, ${alpha})`;
}

function wrapDegrees(value, fallback = 0) {
  const number = Number(value);
  if (!Number.isFinite(number)) return fallback;
  const wrapped = ((number % 360) + 360) % 360;
  const rounded = Math.round(wrapped * 10) / 10;
  return Object.is(rounded, -0) ? 0 : rounded;
}

export function normalizeView3DState(input = {}) {
  const source = input && typeof input === 'object' && !Array.isArray(input) ? input : {};
  return {
    cameraYawDeg: wrapDegrees(source.cameraYawDeg, DEFAULT_VIEW3D_STATE.cameraYawDeg),
    cameraPitchDeg: clamp(toFinite(source.cameraPitchDeg, DEFAULT_VIEW3D_STATE.cameraPitchDeg), -80, 85),
    zoom: clamp(toFinite(source.zoom, DEFAULT_VIEW3D_STATE.zoom), 0.45, 2.6),
    roomYawDeg: wrapDegrees(source.roomYawDeg, DEFAULT_VIEW3D_STATE.roomYawDeg),
    roomPitchDeg: wrapDegrees(source.roomPitchDeg, DEFAULT_VIEW3D_STATE.roomPitchDeg),
    roomRollDeg: wrapDegrees(source.roomRollDeg, DEFAULT_VIEW3D_STATE.roomRollDeg)
  };
}

function dot(a, b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

function cross(a, b) {
  return {
    x: a.y * b.z - a.z * b.y,
    y: a.z * b.x - a.x * b.z,
    z: a.x * b.y - a.y * b.x
  };
}

function normalize(v) {
  const length = Math.hypot(v.x, v.y, v.z);
  if (!(length > 1e-9)) return { x: 1, y: 0, z: 0 };
  return { x: v.x / length, y: v.y / length, z: v.z / length };
}

// Room-space (x width, y depth, z height) to centred world space under rigid
// yaw/pitch/roll orientation. Rotation order: roll about Y, pitch about X,
// yaw about Z.
function rotateRoomVector(x, y, z, view) {
  const roll = view.roomRollDeg * DEG;
  const pitch = view.roomPitchDeg * DEG;
  const yaw = view.roomYawDeg * DEG;
  const cr = Math.cos(roll);
  const sr = Math.sin(roll);
  const cp = Math.cos(pitch);
  const sp = Math.sin(pitch);
  const cy = Math.cos(yaw);
  const sy = Math.sin(yaw);
  const x1 = x * cr + z * sr;
  const y1 = y;
  const z1 = -x * sr + z * cr;
  const x2 = x1;
  const y2 = y1 * cp - z1 * sp;
  const z2 = y1 * sp + z1 * cp;
  return {
    x: x2 * cy - y2 * sy,
    y: x2 * sy + y2 * cy,
    z: z2
  };
}

function roomPointToWorld(room, view, x, y, z) {
  return rotateRoomVector(x - room.width / 2, y - room.depth / 2, z - room.height / 2, view);
}

function createCamera(room, view, width, height) {
  const aspect = width / height;
  const fovRad = FOV_DEG * DEG;
  const radius = Math.max(0.1, 0.5 * Math.hypot(room.width, room.depth, room.height));
  const halfV = fovRad / 2;
  const halfH = Math.atan(Math.tan(halfV) * aspect);
  const fitDistance = (radius / Math.sin(Math.max(0.05, Math.min(halfV, halfH)))) * 1.06;
  const distance = Math.max(radius * 0.75, fitDistance / view.zoom);
  const az = view.cameraYawDeg * DEG;
  const el = view.cameraPitchDeg * DEG;
  const eye = {
    x: distance * Math.cos(el) * Math.sin(az),
    y: -distance * Math.cos(el) * Math.cos(az),
    z: distance * Math.sin(el)
  };
  const forward = normalize({ x: -eye.x, y: -eye.y, z: -eye.z });
  const right = normalize(cross(forward, { x: 0, y: 0, z: 1 }));
  const up = normalize(cross(right, forward));
  return {
    room,
    view,
    width,
    height,
    aspect,
    fovDeg: FOV_DEG,
    fovRad,
    radius,
    distance,
    eye,
    forward,
    right,
    up,
    near: Math.max(0.05, distance * 0.01)
  };
}

function projectWorldPoint(camera, point) {
  const rx = point.x - camera.eye.x;
  const ry = point.y - camera.eye.y;
  const rz = point.z - camera.eye.z;
  const cx = rx * camera.right.x + ry * camera.right.y + rz * camera.right.z;
  const cy = rx * camera.up.x + ry * camera.up.y + rz * camera.up.z;
  const cz = rx * camera.forward.x + ry * camera.forward.y + rz * camera.forward.z;
  if (!(cz > camera.near)) return null;
  const f = 1 / Math.tan(camera.fovRad / 2);
  const ndcX = (cx / cz) * f / camera.aspect;
  const ndcY = (cy / cz) * f;
  return {
    x: (ndcX * 0.5 + 0.5) * camera.width,
    y: (0.5 - ndcY * 0.5) * camera.height,
    depth: cz
  };
}

function projectLocalPoint(camera, x, y, z) {
  const world = roomPointToWorld(camera.room, camera.view, x, y, z);
  return projectWorldPoint(camera, world);
}

function boxCorner(room, index) {
  return {
    x: (index & 1) ? room.width : 0,
    y: (index & 2) ? room.depth : 0,
    z: (index & 4) ? room.height : 0
  };
}

function faceFill(kind) {
  if (kind === 'floor') return COLORS.floor;
  if (kind === 'ceiling') return COLORS.ceiling;
  if (kind === 'front') return COLORS.front;
  return COLORS.wall;
}

function chooseGridStep(maxDimension) {
  for (const step of GRID_STEPS) {
    if (maxDimension / step <= 16) return step;
  }
  return GRID_STEPS[GRID_STEPS.length - 1];
}

function perspectivePixelsPerMeter(camera, depth) {
  return (camera.height * 0.5) / (Math.tan(camera.fovRad / 2) * Math.max(0.001, depth));
}

function handleScreenPoints(camera, def, room) {
  const point = def.localPoint(room);
  const screen = projectLocalPoint(camera, point.x, point.y, point.z);
  if (!screen) return null;
  const span = 0.35;
  const a = projectLocalPoint(
    camera,
    point.x - def.dir.x * span,
    point.y - def.dir.y * span,
    point.z - def.dir.z * span
  );
  const b = projectLocalPoint(
    camera,
    point.x + def.dir.x * span,
    point.y + def.dir.y * span,
    point.z + def.dir.z * span
  );
  return { screen, a, b, point };
}

export function buildRoomView3DScene(roomInput, viewInput, cssWidth, cssHeight) {
  const room = normalizeRoomState(roomInput);
  const view = normalizeView3DState(viewInput);
  const width = Math.max(1, toFinite(cssWidth, 1));
  const height = Math.max(1, toFinite(cssHeight, 1));
  const camera = createCamera(room, view, width, height);
  const corners = new Array(8);
  for (let index = 0; index < 8; index += 1) {
    const local = boxCorner(room, index);
    corners[index] = projectLocalPoint(camera, local.x, local.y, local.z);
  }

  const faces = [];
  if (corners.every((point) => point !== null)) {
    for (const def of FACE_DEFS) {
      const points = def.indices.map((index) => corners[index]);
      const avgDepth = points.reduce((sum, point) => sum + point.depth, 0) / points.length;
      faces.push({
        name: def.name,
        kind: def.kind,
        color: faceFill(def.kind),
        points,
        avgDepth
      });
    }
  }

  const edges = [];
  for (const def of EDGE_DEFS) {
    const a = corners[def.a];
    const b = corners[def.b];
    if (a && b) edges.push({ a, b, front: def.front });
  }

  const grid = [];
  const step = chooseGridStep(Math.max(room.width, room.depth));
  for (let x = step; x < room.width - 1e-6 && grid.length < 64; x += step) {
    const a = projectLocalPoint(camera, x, 0, 0);
    const b = projectLocalPoint(camera, x, room.depth, 0);
    if (a && b) grid.push({ a, b });
  }
  for (let y = step; y < room.depth - 1e-6 && grid.length < 128; y += step) {
    const a = projectLocalPoint(camera, 0, y, 0);
    const b = projectLocalPoint(camera, room.width, y, 0);
    if (a && b) grid.push({ a, b });
  }

  const speakers = [];
  for (let index = 0; index < room.speakers.length; index += 1) {
    const speaker = room.speakers[index];
    const meta = SPEAKERS[index % SPEAKERS.length];
    const base = projectLocalPoint(camera, speaker.x, speaker.y, 0);
    const top = projectLocalPoint(camera, speaker.x, speaker.y, SPEAKER_HEIGHT_M);
    if (!base || !top) continue;
    const radius = clamp(0.16 * perspectivePixelsPerMeter(camera, top.depth), 5, 15);
    speakers.push({ index, label: meta.label, color: meta.color, rgb: meta.rgb, base, top, radius });
  }

  const listenerLocal = room.listener;
  const listenerHead = projectLocalPoint(camera, listenerLocal.x, listenerLocal.y, EAR_HEIGHT_M);
  let listener = null;
  if (listenerHead) {
    const facingRad = (listenerLocal.facingDeg * PI) / 180;
    const dx = Math.sin(facingRad);
    const dy = -Math.cos(facingRad);
    const tip = projectLocalPoint(camera, listenerLocal.x + dx * 0.55, listenerLocal.y + dy * 0.55, EAR_HEIGHT_M);
    const radius = clamp(0.105 * perspectivePixelsPerMeter(camera, listenerHead.depth), 5, 14);
    listener = { head: listenerHead, tip, radius };
  }

  const handles = [];
  for (const def of Object.values(AXIS_DEFS)) {
    const points = handleScreenPoints(camera, def, room);
    if (!points) continue;
    handles.push({
      axis: def.axis,
      label: def.label,
      color: def.color,
      value: def.value(room),
      x: points.screen.x,
      y: points.screen.y,
      depth: points.screen.depth,
      lineA: points.a,
      lineB: points.b
    });
  }

  return { camera, faces, edges, grid, speakers, listener, handles };
}

function strokeLine(ctx, a, b) {
  if (!a || !b) return;
  ctx.beginPath();
  ctx.moveTo(a.x, a.y);
  ctx.lineTo(b.x, b.y);
  ctx.stroke();
}

function drawHaloText(ctx, text, x, y, color, font) {
  ctx.font = font;
  ctx.textAlign = 'center';
  ctx.textBaseline = 'middle';
  ctx.lineWidth = 3;
  ctx.strokeStyle = 'rgba(8, 13, 18, 0.92)';
  ctx.strokeText(text, x, y);
  ctx.fillStyle = color;
  ctx.fillText(text, x, y);
}

function drawFrustumInset(ctx, scene) {
  const { camera } = scene;
  const width = camera.width;
  const height = camera.height;
  if (width < 180 || height < 120) return;
  const w = 108;
  const h = 88;
  const x = 10;
  const y = height - h - 10;
  ctx.save();
  ctx.fillStyle = 'rgba(6, 12, 18, 0.84)';
  ctx.strokeStyle = 'rgba(63, 86, 106, 0.75)';
  ctx.lineWidth = 1;
  ctx.fillRect(x, y, w, h);
  ctx.strokeRect(x + 0.5, y + 0.5, w - 1, h - 1);
  ctx.font = `600 8.5px ${FONT_STACK}`;
  ctx.textAlign = 'left';
  ctx.textBaseline = 'top';
  ctx.fillStyle = 'rgba(143, 161, 179, 0.9)';
  ctx.fillText('VIEW FRUSTUM', x + 6, y + 5);

  ctx.save();
  ctx.beginPath();
  ctx.rect(x + 1, y + 15, w - 2, h - 16);
  ctx.clip();
  const contentW = w - 12;
  const contentH = h - 24;
  const cx = x + w / 2;
  const cy = y + 16 + (h - 16) / 2;
  const room = camera.room;
  const view = camera.view;
  const worldCorners = [];
  let minX = Infinity;
  let maxX = -Infinity;
  let minY = Infinity;
  let maxY = -Infinity;
  for (let index = 0; index < 8; index += 1) {
    const local = boxCorner(room, index);
    const world = rotateRoomVector(
      local.x - room.width / 2,
      local.y - room.depth / 2,
      local.z - room.height / 2,
      view
    );
    worldCorners.push(world);
    minX = Math.min(minX, world.x);
    maxX = Math.max(maxX, world.x);
    minY = Math.min(minY, world.y);
    maxY = Math.max(maxY, world.y);
  }
  const extent = Math.max(maxX - minX, maxY - minY, 0.001);
  const scale = (Math.min(contentW, contentH) * 0.44) / extent;
  const midX = (minX + maxX) / 2;
  const midY = (minY + maxY) / 2;
  const map = (wx, wy) => ({
    x: cx + (wx - midX) * scale,
    y: cy + (wy - midY) * scale
  });

  ctx.beginPath();
  for (const def of EDGE_DEFS) {
    const a = map(worldCorners[def.a].x, worldCorners[def.a].y);
    const b = map(worldCorners[def.b].x, worldCorners[def.b].y);
    ctx.moveTo(a.x, a.y);
    ctx.lineTo(b.x, b.y);
  }
  ctx.strokeStyle = 'rgba(63, 86, 106, 0.85)';
  ctx.lineWidth = 1;
  ctx.stroke();

  const eyeLength = Math.hypot(camera.eye.x, camera.eye.y) || 1;
  const camRadius = Math.min(contentW, contentH) * 0.43;
  const cam = {
    x: cx + (camera.eye.x / eyeLength) * camRadius,
    y: cy + (camera.eye.y / eyeLength) * camRadius
  };
  const dirAngle = Math.atan2(-camera.eye.y, -camera.eye.x);
  const halfH = Math.atan(Math.tan(camera.fovRad / 2) * camera.aspect);
  const rayLength = camRadius * 2.4;
  ctx.beginPath();
  for (const sign of [-1, 1]) {
    const angle = dirAngle + sign * halfH;
    ctx.moveTo(cam.x, cam.y);
    ctx.lineTo(cam.x + Math.cos(angle) * rayLength, cam.y + Math.sin(angle) * rayLength);
  }
  ctx.strokeStyle = 'rgba(103, 232, 249, 0.62)';
  ctx.lineWidth = 1;
  ctx.stroke();
  ctx.beginPath();
  ctx.arc(cam.x, cam.y, 2.6, 0, TAU);
  ctx.fillStyle = '#67e8f9';
  ctx.fill();
  ctx.restore();
  ctx.restore();
}

function drawOverlay(ctx, scene) {
  const { camera } = scene;
  const view = camera.view;
  const width = camera.width;
  const height = camera.height;
  ctx.textAlign = 'left';
  ctx.textBaseline = 'top';
  ctx.font = `11px ${FONT_STACK}`;
  const rows = [
    `view ${Math.round(view.cameraYawDeg)} deg / ${Math.round(view.cameraPitchDeg)} deg | zoom ${view.zoom.toFixed(2)}x | FOV ${camera.fovDeg} deg`
  ];
  if (view.roomYawDeg || view.roomPitchDeg || view.roomRollDeg) {
    rows.push(
      `room yaw ${Math.round(view.roomYawDeg)} | pitch ${Math.round(view.roomPitchDeg)} | roll ${Math.round(view.roomRollDeg)}`
    );
  }
  for (let index = 0; index < rows.length; index += 1) {
    ctx.lineWidth = 3;
    ctx.strokeStyle = 'rgba(8, 13, 18, 0.9)';
    ctx.strokeText(rows[index], 10, 9 + index * 14);
    ctx.fillStyle = COLORS.muted;
    ctx.fillText(rows[index], 10, 9 + index * 14);
  }

  const baseX = width - 40;
  const baseY = 34;
  const axes = [
    { vec: { x: 1, y: 0, z: 0 }, color: '#38bdf8', label: 'X' },
    { vec: { x: 0, y: 1, z: 0 }, color: '#fbbf24', label: 'Y' },
    { vec: { x: 0, y: 0, z: 1 }, color: '#34d399', label: 'Z' }
  ];
  const axisLength = 22;
  ctx.font = `600 9px ${FONT_STACK}`;
  for (const axis of axes) {
    const dx = dot(axis.vec, camera.right) * axisLength;
    const dy = -dot(axis.vec, camera.up) * axisLength;
    ctx.beginPath();
    ctx.moveTo(baseX, baseY);
    ctx.lineTo(baseX + dx, baseY + dy);
    ctx.strokeStyle = axis.color;
    ctx.lineWidth = 1.6;
    ctx.stroke();
    ctx.fillStyle = axis.color;
    ctx.textAlign = 'center';
    ctx.textBaseline = 'middle';
    ctx.fillText(axis.label, baseX + dx * 1.18, baseY + dy * 1.18);
  }

  drawFrustumInset(ctx, scene);
}

export function drawRoomView3D(ctx, cssWidth, cssHeight, roomInput, viewInput, options = {}) {
  if (!ctx || typeof ctx !== 'object') return;
  const scene = buildRoomView3DScene(roomInput, viewInput, cssWidth, cssHeight);
  const { camera } = scene;
  const width = camera.width;
  const height = camera.height;
  const opts = options && typeof options === 'object' ? options : {};

  if (typeof ctx.save === 'function') ctx.save();
  try {
    ctx.fillStyle = COLORS.background;
    ctx.fillRect(0, 0, width, height);
    ctx.lineCap = 'round';
    ctx.lineJoin = 'round';

    const faces = scene.faces.slice().sort((a, b) => b.avgDepth - a.avgDepth);
    for (const face of faces) {
      ctx.beginPath();
      face.points.forEach((point, index) => {
        if (index === 0) ctx.moveTo(point.x, point.y);
        else ctx.lineTo(point.x, point.y);
      });
      ctx.closePath();
      ctx.fillStyle = face.color;
      ctx.fill();
    }

    ctx.beginPath();
    for (const segment of scene.grid) {
      ctx.moveTo(segment.a.x, segment.a.y);
      ctx.lineTo(segment.b.x, segment.b.y);
    }
    ctx.strokeStyle = COLORS.grid;
    ctx.lineWidth = 1;
    ctx.stroke();

    for (const edge of scene.edges) {
      ctx.beginPath();
      ctx.moveTo(edge.a.x, edge.a.y);
      ctx.lineTo(edge.b.x, edge.b.y);
      ctx.strokeStyle = edge.front ? COLORS.edgeFront : COLORS.edge;
      ctx.lineWidth = edge.front ? 1.4 : 1.15;
      ctx.stroke();
    }

    for (const speaker of scene.speakers) {
      ctx.beginPath();
      ctx.moveTo(speaker.base.x, speaker.base.y);
      ctx.lineTo(speaker.top.x, speaker.top.y);
      ctx.strokeStyle = rgba(speaker.rgb, 0.7);
      ctx.lineWidth = 2;
      ctx.stroke();
      ctx.beginPath();
      ctx.arc(speaker.base.x, speaker.base.y, Math.max(2, speaker.radius * 0.34), 0, TAU);
      ctx.fillStyle = rgba(speaker.rgb, 0.35);
      ctx.fill();
      ctx.beginPath();
      ctx.arc(speaker.top.x, speaker.top.y, speaker.radius, 0, TAU);
      ctx.fillStyle = COLORS.listenerFill;
      ctx.fill();
      ctx.strokeStyle = speaker.color;
      ctx.lineWidth = 2;
      ctx.stroke();
      ctx.fillStyle = speaker.color;
      ctx.font = `700 ${Math.max(9, Math.round(speaker.radius * 1.05))}px ${FONT_STACK}`;
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.fillText(speaker.label, speaker.top.x, speaker.top.y + 0.5);
    }

    if (scene.listener) {
      const { head, tip, radius } = scene.listener;
      ctx.beginPath();
      ctx.arc(head.x, head.y, radius, 0, TAU);
      ctx.fillStyle = COLORS.listenerFill;
      ctx.fill();
      ctx.strokeStyle = COLORS.listener;
      ctx.lineWidth = 1.6;
      ctx.stroke();
      ctx.beginPath();
      ctx.arc(head.x, head.y, Math.max(1.5, radius * 0.18), 0, TAU);
      ctx.fillStyle = COLORS.listener;
      ctx.fill();
      if (tip) {
        ctx.beginPath();
        ctx.moveTo(head.x, head.y);
        ctx.lineTo(tip.x, tip.y);
        ctx.strokeStyle = COLORS.listener;
        ctx.lineWidth = 2;
        ctx.stroke();
        const angle = Math.atan2(tip.y - head.y, tip.x - head.x);
        const wing = Math.max(4, radius * 0.55);
        ctx.beginPath();
        ctx.moveTo(tip.x, tip.y);
        ctx.lineTo(tip.x - Math.cos(angle - 0.5) * wing, tip.y - Math.sin(angle - 0.5) * wing);
        ctx.lineTo(tip.x - Math.cos(angle + 0.5) * wing, tip.y - Math.sin(angle + 0.5) * wing);
        ctx.closePath();
        ctx.fillStyle = COLORS.listener;
        ctx.fill();
      }
    }

    for (const handle of scene.handles) {
      ctx.strokeStyle = handle.color;
      ctx.globalAlpha = 0.6;
      strokeLine(ctx, handle.lineA, handle.lineB);
      ctx.globalAlpha = 1;
      ctx.beginPath();
      ctx.arc(handle.x, handle.y, 10, 0, TAU);
      ctx.fillStyle = '#0b131a';
      ctx.fill();
      ctx.strokeStyle = handle.color;
      ctx.lineWidth = 2.2;
      ctx.stroke();
      ctx.fillStyle = handle.color;
      ctx.font = `700 11px ${FONT_STACK}`;
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.fillText(handle.label, handle.x, handle.y + 0.5);
      const tx = clamp(handle.x, 48, width - 48);
      const ty = clamp(handle.y - 21, 14, height - 14);
      drawHaloText(ctx, `${handle.label} ${handle.value.toFixed(2)} m`, tx, ty, handle.color, `600 11px ${FONT_STACK}`);
    }

    drawOverlay(ctx, scene);
    if (opts.showHelp !== false) {
      ctx.font = `10.5px ${FONT_STACK}`;
      ctx.textAlign = 'right';
      ctx.textBaseline = 'bottom';
      ctx.lineWidth = 3;
      ctx.strokeStyle = 'rgba(8, 13, 18, 0.9)';
      const help = 'drag empty space: orbit | shift+drag: rotate room | ctrl+drag: roll | wheel: zoom';
      ctx.strokeText(help, width - 10, height - 9);
      ctx.fillStyle = COLORS.muted;
      ctx.fillText(help, width - 10, height - 9);
    }
  } finally {
    if (typeof ctx.restore === 'function') ctx.restore();
  }
}

export function hitTestRoom3D(px, py, cssWidth, cssHeight, roomInput, viewInput) {
  const scene = buildRoomView3DScene(roomInput, viewInput, cssWidth, cssHeight);
  const x = Number(px);
  const y = Number(py);
  if (!Number.isFinite(x) || !Number.isFinite(y)) return { type: null };
  const radiusSq = HANDLE_HIT_RADIUS * HANDLE_HIT_RADIUS;
  let bestAxis = null;
  let bestDistanceSq = Infinity;
  for (const handle of scene.handles) {
    const dx = x - handle.x;
    const dy = y - handle.y;
    const distanceSq = dx * dx + dy * dy;
    if (distanceSq <= radiusSq && distanceSq < bestDistanceSq) {
      bestDistanceSq = distanceSq;
      bestAxis = handle.axis;
    }
  }
  if (bestAxis) return { type: 'handle', axis: bestAxis };
  return { type: 'background' };
}

/*
 * Screen-space vector for a one-metre change of the given dimension. The 3D
 * room is centred in view, so the moving wall/corner handle shifts by 0.5 m in
 * world space per metre of dimension change. Dotting a pointer drag with this
 * vector (and dividing by its squared length) yields the dimension delta.
 */
export function getDimensionDragVector3D(axis, roomInput, viewInput, cssWidth, cssHeight) {
  const def = AXIS_DEFS[axis];
  if (!def) return { dx: 0, dy: 0 };
  const room = normalizeRoomState(roomInput);
  const view = normalizeView3DState(viewInput);
  const width = Math.max(1, toFinite(cssWidth, 1));
  const height = Math.max(1, toFinite(cssHeight, 1));
  const camera = createCamera(room, view, width, height);
  const local = def.localPoint(room);
  const world = roomPointToWorld(room, view, local.x, local.y, local.z);
  const dirWorld = rotateRoomVector(def.dir.x, def.dir.y, def.dir.z, view);
  const moved = {
    x: world.x + dirWorld.x * 0.5,
    y: world.y + dirWorld.y * 0.5,
    z: world.z + dirWorld.z * 0.5
  };
  const a = projectWorldPoint(camera, world);
  const b = projectWorldPoint(camera, moved);
  if (!a || !b) return { dx: 0, dy: 0 };
  return { dx: b.x - a.x, dy: b.y - a.y };
}
