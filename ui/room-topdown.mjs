/*
 * Equalizer APO Studio room simulator top-down canvas helpers.
 * Pure canvas 2D drawing and hit-testing in CSS pixel coordinates; the caller
 * is responsible for any device-pixel-ratio transform on the context.
 */

import { EAR_TO_EAR_M, normalizeRoomState } from './room-data.mjs';

const TAU = Math.PI * 2;
const MAX_RAYS = 48;
const GRID_STEPS = [0.1, 0.2, 0.25, 0.5, 1, 2, 5, 10];
const NEUTRAL_RGB = [148, 163, 184];
const FONT_STACK = '"Segoe UI", system-ui, sans-serif';

const COLORS = Object.freeze({
  background: '#080d12',
  floor: '#0b131a',
  grid: '#16222d',
  wall: '#3f566a',
  wallFront: 'rgba(103, 232, 249, 0.55)',
  label: '#8fa1b3',
  listener: '#e6edf5',
  listenerFill: '#16232f',
  ear: '#b8c7d8'
});

const SPEAKERS = Object.freeze([
  Object.freeze({ label: 'A', color: '#22d3ee', rgb: [34, 211, 238] }),
  Object.freeze({ label: 'B', color: '#fbbf24', rgb: [251, 191, 36] })
]);

function toFinite(value, fallback = 0) {
  const number = Number(value);
  return Number.isFinite(number) ? number : fallback;
}

function clamp(value, min, max) {
  return Math.min(max, Math.max(min, value));
}

function positiveSize(value) {
  return Math.max(0, toFinite(value, 0));
}

function rgba(rgb, alpha) {
  return `rgba(${rgb[0]}, ${rgb[1]}, ${rgb[2]}, ${alpha})`;
}

function foldCoord(value, size) {
  if (!Number.isFinite(value) || !(size > 0)) return 0;
  const period = size * 2;
  let local = value % period;
  if (local < 0) local += period;
  return clamp(local <= size ? local : period - local, 0, size);
}

function readPoint(value) {
  if (!value) return null;
  if (Array.isArray(value)) {
    if (value.length < 2) return null;
    const x = Number(value[0]);
    const y = Number(value[1]);
    return Number.isFinite(x) && Number.isFinite(y) ? { x, y } : null;
  }
  if (typeof value === 'object') {
    const x = Number(value.x);
    const y = Number(value.y);
    return Number.isFinite(x) && Number.isFinite(y) ? { x, y } : null;
  }
  return null;
}

function readPolyline(value) {
  if (!Array.isArray(value) || value.length < 2) return null;
  const points = [];
  for (let index = 0; index < value.length; index += 1) {
    const point = readPoint(value[index]);
    if (!point) return null;
    points.push(point);
  }
  return points;
}

function readImagePoint(path) {
  const nested = readPoint(path.image);
  if (nested) return nested;
  if (path.imageX !== undefined || path.imageY !== undefined) {
    const x = Number(path.imageX);
    const y = Number(path.imageY);
    if (Number.isFinite(x) && Number.isFinite(y)) return { x, y };
  }
  return readPoint(path);
}

function readSpeakerIndex(path) {
  return pickSpeakerIndex([path.speakerIndex, path.sourceIndex, path.speaker]);
}

function pickSpeakerIndex(candidates) {
  for (let index = 0; index < candidates.length; index += 1) {
    const candidate = candidates[index];
    if (typeof candidate === 'number' && Number.isFinite(candidate)) {
      return clamp(Math.round(candidate), 0, 1);
    }
    if (typeof candidate === 'string') {
      const text = candidate.trim().toUpperCase();
      if (text === 'A' || text === '0') return 0;
      if (text === 'B' || text === '1') return 1;
    }
  }
  return -1;
}

function hasSpeakerIndex(path) {
  return pickSpeakerIndex([path.speakerIndex, path.sourceIndex, path.speaker]) >= 0;
}

function nearestSpeakerIndex(room, point) {
  let best = 0;
  let bestDistance = Infinity;
  for (let index = 0; index < room.speakers.length; index += 1) {
    const speaker = room.speakers[index];
    const dx = speaker.x - point.x;
    const dy = speaker.y - point.y;
    const distance = dx * dx + dy * dy;
    if (distance < bestDistance) {
      bestDistance = distance;
      best = index;
    }
  }
  return clamp(best, 0, 1);
}

function inferSpeakerIndexFromPolyline(room, polyline) {
  const first = polyline[0];
  const last = polyline[polyline.length - 1];
  let best = 0;
  let bestDistance = Infinity;
  for (let index = 0; index < room.speakers.length; index += 1) {
    const speaker = room.speakers[index];
    const dFirst = (speaker.x - first.x) ** 2 + (speaker.y - first.y) ** 2;
    const dLast = (speaker.x - last.x) ** 2 + (speaker.y - last.y) ** 2;
    const distance = Math.min(dFirst, dLast);
    if (distance < bestDistance) {
      bestDistance = distance;
      best = index;
    }
  }
  return clamp(best, 0, 1);
}

function axisCrossingParams(start, end, size) {
  const result = [];
  if (!Number.isFinite(start) || !Number.isFinite(end) || !(size > 0)) return result;
  const delta = end - start;
  if (Math.abs(delta) < 1e-12) return result;
  const lo = Math.min(start, end);
  const hi = Math.max(start, end);
  const first = Math.floor(lo / size) - 1;
  const last = Math.min(Math.ceil(hi / size) + 1, first + 96);
  for (let k = first; k <= last; k += 1) {
    const t = (k * size - start) / delta;
    if (t > 1e-9 && t < 1 - 1e-9) result.push(t);
  }
  return result;
}

function reconstructImagePath(image, receiver, room) {
  const rx = clamp(receiver.x, 0, room.width);
  const ry = clamp(receiver.y, 0, room.depth);
  const params = axisCrossingParams(rx, image.x, room.width)
    .concat(axisCrossingParams(ry, image.y, room.depth));
  params.sort((a, b) => a - b);
  const bounces = [];
  let lastT = -Infinity;
  for (let index = 0; index < params.length; index += 1) {
    const t = params[index];
    if (t - lastT < 1e-7) continue;
    lastT = t;
    const px = rx + t * (image.x - rx);
    const py = ry + t * (image.y - ry);
    bounces.push({ x: foldCoord(px, room.width), y: foldCoord(py, room.depth) });
  }
  return { bounces, receiver: { x: rx, y: ry } };
}

function resolvePath(path, room) {
  if (!path || typeof path !== 'object') return null;
  const listener = room.listener;
  const explicit = readPolyline(path.points) || readPolyline(path.vertices) || readPolyline(path.polyline);
  if (explicit) {
    const polyline = explicit.map((point) => ({
      x: clamp(point.x, 0, room.width),
      y: clamp(point.y, 0, room.depth)
    }));
    const bounceCount = Math.max(0, polyline.length - 2);
    const givenOrder = Number(path.order);
    const order = Number.isFinite(givenOrder)
      ? Math.max(bounceCount, Math.max(0, Math.round(givenOrder)))
      : bounceCount;
    const speakerIndex = hasSpeakerIndex(path)
      ? readSpeakerIndex(path)
      : inferSpeakerIndexFromPolyline(room, polyline);
    return { polyline, order, speakerIndex };
  }

  const image = readImagePoint(path);
  if (!image) return null;
  const receiverInput = readPoint(path.receiver) || readPoint(path.list);
  const receiver = receiverInput || { x: listener.x, y: listener.y };
  const explicitSource = readPoint(path.source) || readPoint(path.origin);
  const foldedSource = {
    x: foldCoord(image.x, room.width),
    y: foldCoord(image.y, room.depth)
  };
  const speakerIndex = hasSpeakerIndex(path)
    ? readSpeakerIndex(path)
    : nearestSpeakerIndex(room, explicitSource || foldedSource);
  const speaker = room.speakers[clamp(speakerIndex, 0, room.speakers.length - 1)];
  const source = explicitSource
    ? { x: clamp(explicitSource.x, 0, room.width), y: clamp(explicitSource.y, 0, room.depth) }
    : { x: speaker.x, y: speaker.y };
  const reconstructed = reconstructImagePath(image, receiver, room);
  const bounces = reconstructed.bounces;
  const polyline = [{ x: source.x, y: source.y }];
  for (let index = bounces.length - 1; index >= 0; index -= 1) {
    polyline.push(bounces[index]);
  }
  polyline.push(reconstructed.receiver);
  const givenOrder = Number(path.order);
  const order = bounces.length > 0
    ? (Number.isFinite(givenOrder)
      ? Math.max(bounces.length, Math.max(0, Math.round(givenOrder)))
      : bounces.length)
    : (Number.isFinite(givenOrder) ? Math.max(0, Math.round(givenOrder)) : 0);
  return { polyline, order, speakerIndex: clamp(speakerIndex, 0, 1) };
}

export function createTopDownLayout(cssWidth, cssHeight, roomInput, fixedStage = null) {
  const room = normalizeRoomState(roomInput);
  const width = positiveSize(cssWidth);
  const height = positiveSize(cssHeight);
  const fontSize = clamp(Math.min(width, height) * 0.032, 9, 12);
  let scalePxPerM = 0;
  let roomRect = { x: 0, y: 0, w: 0, h: 0 };
  const stage = fixedStage && typeof fixedStage === 'object' ? fixedStage : null;
  const fixedScale = stage ? toFinite(stage.scalePxPerM, 0) : 0;
  const fixedOriginX = stage ? toFinite(stage.originX, NaN) : NaN;
  const fixedOriginY = stage ? toFinite(stage.originY, NaN) : NaN;
  if (fixedScale > 0 && Number.isFinite(fixedOriginX) && Number.isFinite(fixedOriginY)) {
    // During a resize drag the scale and anchored wall stay fixed so the
    // dragged edge tracks the pointer instead of re-centering every frame.
    scalePxPerM = fixedScale;
    roomRect = {
      x: fixedOriginX,
      y: fixedOriginY,
      w: room.width * scalePxPerM,
      h: room.depth * scalePxPerM
    };
  } else {
    const marginX = Math.min(
      Math.max(clamp(width * 0.075, fontSize + 10, 48)),
      width * 0.22
    );
    const marginTop = Math.min(
      Math.max(clamp(height * 0.085, fontSize + 11, 40)),
      height * 0.2
    );
    const marginBottom = Math.min(
      Math.max(clamp(height * 0.055, fontSize + 8, 26)),
      height * 0.18
    );
    const availableWidth = Math.max(0, width - marginX * 2);
    const availableHeight = Math.max(0, height - marginTop - marginBottom);
    const rawScale = Math.min(availableWidth / room.width, availableHeight / room.depth);
    scalePxPerM = Number.isFinite(rawScale) && rawScale > 0 ? rawScale : 0;
    const roomW = room.width * scalePxPerM;
    const roomH = room.depth * scalePxPerM;
    const rectX = marginX + (availableWidth - roomW) / 2;
    const rectY = marginTop + (availableHeight - roomH) / 2;
    roomRect = { x: rectX, y: rectY, w: roomW, h: roomH };
  }

  function roomToCanvas(x, y) {
    return {
      x: roomRect.x + toFinite(x, 0) * scalePxPerM,
      y: roomRect.y + toFinite(y, 0) * scalePxPerM
    };
  }

  function canvasToRoom(px, py) {
    if (!(roomRect.w > 0) || !(roomRect.h > 0)) return { x: 0, y: 0 };
    const nx = clamp((toFinite(px, roomRect.x) - roomRect.x) / roomRect.w, 0, 1);
    const ny = clamp((toFinite(py, roomRect.y) - roomRect.y) / roomRect.h, 0, 1);
    return { x: nx * room.width, y: ny * room.depth };
  }

  function canvasToRoomUnclamped(px, py) {
    if (!(roomRect.w > 0) || !(roomRect.h > 0) || !(scalePxPerM > 0)) return { x: 0, y: 0 };
    return {
      x: (toFinite(px, roomRect.x) - roomRect.x) / scalePxPerM,
      y: (toFinite(py, roomRect.y) - roomRect.y) / scalePxPerM
    };
  }

  return { roomRect, roomToCanvas, canvasToRoom, canvasToRoomUnclamped, scalePxPerM };
}

function speakerIconRadius(layout) {
  return clamp(Math.min(layout.roomRect.w, layout.roomRect.h) * 0.045, 7, 15);
}

function listenerHeadRadius(layout) {
  return clamp(EAR_TO_EAR_M * 0.5 * layout.scalePxPerM * 1.5, 7, 18);
}

function hitRadius(layout) {
  return clamp(Math.max(speakerIconRadius(layout), listenerHeadRadius(layout)) + 8, 12, 26);
}

function chooseGridStep(scale) {
  const target = 34 / scale;
  for (let index = 0; index < GRID_STEPS.length; index += 1) {
    if (GRID_STEPS[index] >= target) return GRID_STEPS[index];
  }
  return GRID_STEPS[GRID_STEPS.length - 1];
}

function drawGrid(ctx, room, layout) {
  const rect = layout.roomRect;
  const scale = layout.scalePxPerM;
  if (!(scale > 0) || rect.w < 6 || rect.h < 6) return;
  const step = chooseGridStep(scale);
  const xCount = Math.min(64, Math.floor((room.width - 1e-9) / step));
  const yCount = Math.min(64, Math.floor((room.depth - 1e-9) / step));
  ctx.beginPath();
  for (let index = 1; index <= xCount; index += 1) {
    const x = index * step;
    if (x >= room.width - 1e-9) break;
    const px = rect.x + x * scale;
    ctx.moveTo(px, rect.y + 1);
    ctx.lineTo(px, rect.y + rect.h - 1);
  }
  for (let index = 1; index <= yCount; index += 1) {
    const y = index * step;
    if (y >= room.depth - 1e-9) break;
    const py = rect.y + y * scale;
    ctx.moveTo(rect.x + 1, py);
    ctx.lineTo(rect.x + rect.w - 1, py);
  }
  ctx.strokeStyle = COLORS.grid;
  ctx.lineWidth = 1;
  ctx.stroke();
}

function drawSimulationRays(ctx, simulation, room, layout, options) {
  const rawPaths = Array.isArray(simulation)
    ? simulation
    : (simulation && typeof simulation === 'object' && Array.isArray(simulation.paths)
      ? simulation.paths
      : []);
  if (rawPaths.length === 0) return;
  const limit = clamp(Math.round(toFinite(options.maxRays, MAX_RAYS)), 1, 256);
  const entries = [];
  for (let index = 0; index < rawPaths.length; index += 1) {
    const resolved = resolvePath(rawPaths[index], room);
    if (!resolved || resolved.polyline.length < 2) continue;
    entries.push({
      polyline: resolved.polyline,
      order: resolved.order,
      speakerIndex: resolved.speakerIndex,
      sourceOrder: index
    });
  }
  if (entries.length === 0) return;
  entries.sort((a, b) => (a.order - b.order) || (a.sourceOrder - b.sourceOrder));
  const count = Math.min(entries.length, limit);
  const canDash = typeof ctx.setLineDash === 'function';
  for (let index = 0; index < count; index += 1) {
    const entry = entries[index];
    const speaker = SPEAKERS[entry.speakerIndex] || null;
    const rgb = speaker ? speaker.rgb : NEUTRAL_RGB;
    const direct = entry.order <= 0;
    const alpha = direct ? 0.55 : Math.max(0.08, 0.34 - (entry.order - 1) * 0.075);
    ctx.beginPath();
    for (let pointIndex = 0; pointIndex < entry.polyline.length; pointIndex += 1) {
      const point = entry.polyline[pointIndex];
      const canvasPoint = layout.roomToCanvas(point.x, point.y);
      if (pointIndex === 0) ctx.moveTo(canvasPoint.x, canvasPoint.y);
      else ctx.lineTo(canvasPoint.x, canvasPoint.y);
    }
    if (canDash) ctx.setLineDash(direct ? [] : [4, 4]);
    ctx.strokeStyle = rgba(rgb, alpha);
    ctx.lineWidth = direct ? 1.4 : 1;
    ctx.stroke();
  }
  if (canDash) ctx.setLineDash([]);
}

function drawSpeakerCone(ctx, from, to, radius, rgb) {
  const dx = toFinite(to.x) - toFinite(from.x);
  const dy = toFinite(to.y) - toFinite(from.y);
  const angle = Math.hypot(dx, dy) > 1e-6 ? Math.atan2(dy, dx) : -Math.PI / 2;
  const half = Math.PI / 6;
  ctx.beginPath();
  ctx.moveTo(from.x, from.y);
  ctx.arc(from.x, from.y, radius, angle - half, angle + half);
  ctx.closePath();
  ctx.fillStyle = rgba(rgb, 0.11);
  ctx.fill();
  ctx.strokeStyle = rgba(rgb, 0.38);
  ctx.lineWidth = 1;
  ctx.stroke();
  ctx.beginPath();
  ctx.moveTo(from.x + Math.cos(angle) * radius * 0.3, from.y + Math.sin(angle) * radius * 0.3);
  ctx.lineTo(from.x + Math.cos(angle) * radius, from.y + Math.sin(angle) * radius);
  ctx.strokeStyle = rgba(rgb, 0.3);
  ctx.stroke();
}

function drawSpeakerIcon(ctx, position, radius, speaker) {
  ctx.beginPath();
  ctx.arc(position.x, position.y, radius, 0, TAU);
  ctx.fillStyle = COLORS.floor;
  ctx.fill();
  ctx.strokeStyle = speaker.color;
  ctx.lineWidth = 2;
  ctx.stroke();
  ctx.beginPath();
  ctx.arc(position.x, position.y, Math.max(1.5, radius - 4), 0, TAU);
  ctx.strokeStyle = rgba(speaker.rgb, 0.35);
  ctx.lineWidth = 1;
  ctx.stroke();
  ctx.fillStyle = speaker.color;
  ctx.font = `700 ${Math.max(9, Math.round(radius * 1.1))}px ${FONT_STACK}`;
  ctx.textAlign = 'center';
  ctx.textBaseline = 'middle';
  ctx.fillText(speaker.label, position.x, position.y + 0.5);
}

function drawListener(ctx, position, layout, facingDeg) {
  const headR = listenerHeadRadius(layout);
  const earR = Math.max(2.5, headR * 0.42);
  const rad = (toFinite(facingDeg, 0) * Math.PI) / 180;
  const fx = Math.sin(rad);
  const fy = -Math.cos(rad);
  const rx = Math.cos(rad);
  const ry = Math.sin(rad);

  ctx.fillStyle = COLORS.ear;
  for (let side = -1; side <= 1; side += 2) {
    ctx.beginPath();
    ctx.arc(position.x + rx * headR * side, position.y + ry * headR * side, earR, 0, TAU);
    ctx.fill();
  }

  ctx.beginPath();
  ctx.arc(position.x, position.y, headR, 0, TAU);
  ctx.fillStyle = COLORS.listenerFill;
  ctx.fill();
  ctx.strokeStyle = COLORS.listener;
  ctx.lineWidth = 1.8;
  ctx.stroke();

  const tipX = position.x + fx * headR * 2.6;
  const tipY = position.y + fy * headR * 2.6;
  ctx.beginPath();
  ctx.moveTo(position.x + fx * (headR + 1.5), position.y + fy * (headR + 1.5));
  ctx.lineTo(tipX, tipY);
  ctx.strokeStyle = COLORS.listener;
  ctx.lineWidth = 2;
  ctx.stroke();

  const back = headR * 0.85;
  const wing = headR * 0.5;
  ctx.beginPath();
  ctx.moveTo(tipX, tipY);
  ctx.lineTo(tipX - fx * back - rx * wing, tipY - fy * back - ry * wing);
  ctx.lineTo(tipX - fx * back + rx * wing, tipY - fy * back + ry * wing);
  ctx.closePath();
  ctx.fillStyle = COLORS.listener;
  ctx.fill();

  ctx.beginPath();
  ctx.arc(position.x, position.y, Math.max(1.5, headR * 0.16), 0, TAU);
  ctx.fill();
}

function drawDimensions(ctx, room, layout, fontSize) {
  const rect = layout.roomRect;
  ctx.fillStyle = COLORS.label;
  ctx.font = `${fontSize}px ${FONT_STACK}`;
  ctx.textAlign = 'center';
  ctx.textBaseline = 'bottom';
  ctx.fillText(
    `${room.width.toFixed(2)} m`,
    rect.x + rect.w / 2,
    Math.max(fontSize + 1, rect.y - 5)
  );

  ctx.save();
  ctx.translate(Math.max(fontSize + 2, rect.x - 6), rect.y + rect.h / 2);
  ctx.rotate(-Math.PI / 2);
  ctx.textAlign = 'center';
  ctx.textBaseline = 'bottom';
  ctx.fillText(`${room.depth.toFixed(2)} m`, 0, 0);
  ctx.restore();
}

function drawResizeHandles(ctx, layout) {
  const rect = layout.roomRect;
  if (!(rect.w > 0) || !(rect.h > 0)) return;
  const accent = 'rgba(103, 232, 249, 0.72)';
  const cornerSize = 7;
  const edges = [
    [rect.x + rect.w / 2, rect.y, 18, 4],
    [rect.x + rect.w / 2, rect.y + rect.h, 18, 4],
    [rect.x, rect.y + rect.h / 2, 4, 18],
    [rect.x + rect.w, rect.y + rect.h / 2, 4, 18]
  ];
  ctx.fillStyle = accent;
  for (const [cx, cy, w, h] of edges) {
    ctx.fillRect(cx - w / 2, cy - h / 2, w, h);
  }
  ctx.fillStyle = COLORS.floor;
  ctx.strokeStyle = accent;
  ctx.lineWidth = 1.5;
  const corners = [
    [rect.x, rect.y],
    [rect.x + rect.w, rect.y],
    [rect.x, rect.y + rect.h],
    [rect.x + rect.w, rect.y + rect.h]
  ];
  for (const [cx, cy] of corners) {
    ctx.fillRect(cx - cornerSize / 2, cy - cornerSize / 2, cornerSize, cornerSize);
    ctx.strokeRect(cx - cornerSize / 2, cy - cornerSize / 2, cornerSize, cornerSize);
  }
}

export function drawRoomTopDown(ctx, cssWidth, cssHeight, roomInput, simulation = null, options = {}) {
  if (!ctx || typeof ctx !== 'object') return;
  const room = normalizeRoomState(roomInput);
  const opts = options && typeof options === 'object' ? options : {};
  const layout = createTopDownLayout(cssWidth, cssHeight, room, opts.fixedStage || null);
  const width = positiveSize(cssWidth);
  const height = positiveSize(cssHeight);
  const rect = layout.roomRect;
  const fontSize = clamp(Math.min(width, height) * 0.032, 9, 12);
  const showGrid = opts.showGrid !== false;
  const showCones = opts.showCones !== false;
  const showRays = opts.showRays !== false && simulation != null;
  const showHandles = opts.showHandles !== false;
  const hasRoomArea = rect.w > 0 && rect.h > 0;

  if (typeof ctx.save === 'function') ctx.save();
  try {
    ctx.fillStyle = COLORS.background;
    ctx.fillRect(0, 0, width, height);
    ctx.lineCap = 'butt';
    ctx.lineJoin = 'round';
    if (typeof ctx.setLineDash === 'function') ctx.setLineDash([]);

    if (hasRoomArea) {
      ctx.fillStyle = COLORS.floor;
      ctx.fillRect(rect.x, rect.y, rect.w, rect.h);
      if (showGrid) drawGrid(ctx, room, layout);
    }

    if (hasRoomArea && showRays) drawSimulationRays(ctx, simulation, room, layout, opts);

    if (hasRoomArea) {
      ctx.strokeStyle = COLORS.wall;
      ctx.lineWidth = 2;
      ctx.strokeRect(rect.x + 1, rect.y + 1, Math.max(0, rect.w - 2), Math.max(0, rect.h - 2));
      ctx.strokeStyle = COLORS.wallFront;
      ctx.beginPath();
      ctx.moveTo(rect.x, rect.y);
      ctx.lineTo(rect.x + rect.w, rect.y);
      ctx.stroke();
    }

    const listenerPosition = layout.roomToCanvas(room.listener.x, room.listener.y);
    const iconR = speakerIconRadius(layout);
    const headR = listenerHeadRadius(layout);
    const minRoomSide = Math.min(rect.w, rect.h);

    for (let index = 0; index < room.speakers.length; index += 1) {
      const speaker = SPEAKERS[index % SPEAKERS.length];
      const position = layout.roomToCanvas(room.speakers[index].x, room.speakers[index].y);
      if (showCones) {
        const distance = Math.hypot(listenerPosition.x - position.x, listenerPosition.y - position.y);
        const coneRadius = clamp(
          Math.min(distance * 0.5, minRoomSide * 0.25),
          Math.max(iconR * 1.6, headR * 1.6),
          64
        );
        drawSpeakerCone(ctx, position, listenerPosition, coneRadius, speaker.rgb);
      }
      drawSpeakerIcon(ctx, position, iconR, speaker);
    }

    drawListener(ctx, listenerPosition, layout, room.listener.facingDeg);
    if (hasRoomArea) {
      drawDimensions(ctx, room, layout, fontSize);
      if (showHandles) drawResizeHandles(ctx, layout);
    }
  } finally {
    if (typeof ctx.restore === 'function') ctx.restore();
  }
}

export function hitTestTopDown(px, py, cssWidth, cssHeight, roomInput, fixedStage = null) {
  const room = normalizeRoomState(roomInput);
  const layout = createTopDownLayout(cssWidth, cssHeight, room, fixedStage);
  if (positiveSize(cssWidth) <= 0 || positiveSize(cssHeight) <= 0) return { type: null };
  if (!(layout.roomRect.w > 0) || !(layout.roomRect.h > 0)) return { type: null };
  const x = Number(px);
  const y = Number(py);
  if (!Number.isFinite(x) || !Number.isFinite(y)) return { type: null };
  const radius = hitRadius(layout);
  const radiusSq = radius * radius;
  let bestType = null;
  let bestIndex = -1;
  let bestDistanceSq = Infinity;

  const consider = (type, point, index) => {
    const dx = x - point.x;
    const dy = y - point.y;
    const distanceSq = dx * dx + dy * dy;
    if (distanceSq <= radiusSq && distanceSq < bestDistanceSq) {
      bestDistanceSq = distanceSq;
      bestType = type;
      bestIndex = index;
    }
  };

  const listenerPosition = layout.roomToCanvas(room.listener.x, room.listener.y);
  consider('listener', listenerPosition, -1);
  for (let index = 0; index < room.speakers.length; index += 1) {
    const speaker = room.speakers[index];
    consider('speaker', layout.roomToCanvas(speaker.x, speaker.y), index);
  }

  if (bestType === 'speaker') return { type: 'speaker', index: bestIndex };
  if (bestType === 'listener') return { type: 'listener' };

  const rect = layout.roomRect;
  const right = rect.x + rect.w;
  const bottom = rect.y + rect.h;
  const cornerSlop = 12;
  const edgeSlop = 8;
  const nearLeft = Math.abs(x - rect.x) <= cornerSlop;
  const nearRight = Math.abs(x - right) <= cornerSlop;
  const nearTop = Math.abs(y - rect.y) <= cornerSlop;
  const nearBottom = Math.abs(y - bottom) <= cornerSlop;
  const edges = [];
  if ((nearLeft && nearTop) || (nearRight && nearTop) || (nearLeft && nearBottom) || (nearRight && nearBottom)) {
    if (nearLeft) edges.push('left');
    if (nearRight) edges.push('right');
    if (nearTop) edges.push('top');
    if (nearBottom) edges.push('bottom');
  } else {
    const withinX = x >= rect.x - edgeSlop && x <= right + edgeSlop;
    const withinY = y >= rect.y - edgeSlop && y <= bottom + edgeSlop;
    if (withinY && Math.abs(x - rect.x) <= edgeSlop) edges.push('left');
    else if (withinY && Math.abs(x - right) <= edgeSlop) edges.push('right');
    if (withinX && Math.abs(y - rect.y) <= edgeSlop) edges.push('top');
    else if (withinX && Math.abs(y - bottom) <= edgeSlop) edges.push('bottom');
  }
  if (edges.length > 0) return { type: 'room-resize', edges };
  return { type: null };
}
