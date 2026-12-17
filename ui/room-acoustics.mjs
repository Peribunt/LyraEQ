/*
 * Equalizer APO Studio room acoustics: exact 3D rectangular shoebox
 * image-source enumeration, reflection summaries, and listener ear geometry.
 * Pure ESM, deterministic, dependency-free.
 */

import {
  EAR_HEIGHT_M,
  EAR_TO_EAR_M,
  SPEAKER_HEIGHT_M,
  normalizeRoomState,
  speedOfSound
} from './room-data.mjs';

const DEG_TO_RAD = Math.PI / 180;
const MAX_SUPPORTED_ORDER = 10;

function clamp(value, min, max, fallback) {
  const number = Number(value);
  return Number.isFinite(number) ? Math.min(max, Math.max(min, number)) : fallback;
}

function resolveOrder(value, fallback) {
  const number = Number(value);
  if (!Number.isFinite(number)) return fallback;
  return Math.min(MAX_SUPPORTED_ORDER, Math.max(0, Math.round(number)));
}

function resolveTime(value, fallback) {
  const number = Number(value);
  if (!Number.isFinite(number) || number <= 0) return fallback;
  return number;
}

/*
 * One-dimensional image family for a dimension of length L with source at s.
 * For integer index i:
 *   i even: x = i*L + s,   bounce count |i|
 *   i odd:  x = (i+1)*L - s, bounce count |i|
 * The two families are the images reached by starting toward the -face or
 * +face; order equals |i| and the returned coordinate is exact.
 */
function image1D(source, length, index) {
  if ((index & 1) === 0) return index * length + source;
  return (index + 1) * length - source;
}

function verticalHits(index) {
  if (index === 0) return { floor: 0, ceiling: 0 };
  const magnitude = Math.abs(index);
  const lower = Math.floor(magnitude / 2);
  const upper = Math.ceil(magnitude / 2);
  return index < 0
    ? { floor: upper, ceiling: lower }
    : { floor: lower, ceiling: upper };
}

/**
 * Enumerate image sources between a point source and receiver in a
 * rectangular room. Returns direct path (order 0) plus reflections sorted by
 * delay ascending.
 */
export function enumerateImageSources(roomInput, source, receiver, options = {}) {
  const room = normalizeRoomState(roomInput);
  const opts = options && typeof options === 'object' ? options : {};
  const maxOrder = resolveOrder(opts.maxOrder, room.reflectionOrder);
  const maxTimeSec = resolveTime(
    opts.maxTimeSec,
    room.maxReflectionTimeMs / 1000
  );
  const soundSpeed = resolveTime(opts.soundSpeed, speedOfSound(room.temperatureC));

  const srcInput = source && typeof source === 'object' ? source : {};
  const rcvInput = receiver && typeof receiver === 'object' ? receiver : {};
  const sx = clamp(srcInput.x, 0, room.width, room.width / 2);
  const sy = clamp(srcInput.y, 0, room.depth, room.depth / 2);
  const sz = clamp(srcInput.z, 0, room.height, SPEAKER_HEIGHT_M);
  const rx = clamp(rcvInput.x, 0, room.width, room.width / 2);
  const ry = clamp(rcvInput.y, 0, room.depth, room.depth / 2);
  const rz = clamp(rcvInput.z, 0, room.height, EAR_HEIGHT_M);

  const maxBounces = maxOrder;
  const candidates = [];

  for (let ix = -maxBounces; ix <= maxBounces; ix++) {
    const orderX = Math.abs(ix);
    const px = image1D(sx, room.width, ix);
    for (let iy = -maxBounces; iy <= maxBounces; iy++) {
      const orderY = Math.abs(iy);
      if (orderX + orderY > maxOrder) continue;
      const py = image1D(sy, room.depth, iy);
      for (let iz = -maxBounces; iz <= maxBounces; iz++) {
        const orderZ = Math.abs(iz);
        const order = orderX + orderY + orderZ;
        if (order > maxOrder) continue;
        const pz = image1D(sz, room.height, iz);

        const dx = rx - px;
        const dy = ry - py;
        const dz = rz - pz;
        const distanceM = Math.sqrt(dx * dx + dy * dy + dz * dz);
        if (!Number.isFinite(distanceM)) continue;
        if (order > 0 && distanceM / soundSpeed > maxTimeSec) continue;

        const hitsZ = verticalHits(iz);
        candidates.push({
          order,
          x: px,
          y: py,
          z: pz,
          distanceM,
          delayMs: (distanceM / soundSpeed) * 1000,
          bounces: { x: orderX, y: orderY, z: orderZ },
          hits: {
            wall: orderX + orderY,
            floor: hitsZ.floor,
            ceiling: hitsZ.ceiling
          }
        });
      }
    }
  }

  // Keep the lowest-order path when image coordinates coincide (e.g. a
  // source exactly on a wall), then order the surviving paths by delay.
  candidates.sort((a, b) => {
    if (a.order !== b.order) return a.order - b.order;
    if (a.delayMs !== b.delayMs) return a.delayMs - b.delayMs;
    if (a.x !== b.x) return a.x - b.x;
    if (a.y !== b.y) return a.y - b.y;
    return a.z - b.z;
  });
  const seen = new Set();
  const results = [];
  for (const candidate of candidates) {
    const key = `${candidate.x}|${candidate.y}|${candidate.z}`;
    if (seen.has(key)) continue;
    seen.add(key);
    results.push(candidate);
  }
  results.sort((a, b) => {
    if (a.delayMs !== b.delayMs) return a.delayMs - b.delayMs;
    if (a.order !== b.order) return a.order - b.order;
    if (a.x !== b.x) return a.x - b.x;
    if (a.y !== b.y) return a.y - b.y;
    return a.z - b.z;
  });

  return results;
}

/**
 * Listener ear positions, facing direction, and right-axis unit vector.
 */
export function earPositions(roomInput) {
  const room = normalizeRoomState(roomInput);
  const facingDeg = clamp(room.listener.facingDeg, -360, 720, 0);
  const facingRad = facingDeg * DEG_TO_RAD;
  const rightVec = {
    x: Math.cos(facingRad),
    y: Math.sin(facingRad)
  };
  const halfSpan = EAR_TO_EAR_M / 2;
  const cx = room.listener.x;
  const cy = room.listener.y;
  return {
    left: {
      x: cx - rightVec.x * halfSpan,
      y: cy - rightVec.y * halfSpan,
      z: EAR_HEIGHT_M
    },
    right: {
      x: cx + rightVec.x * halfSpan,
      y: cy + rightVec.y * halfSpan,
      z: EAR_HEIGHT_M
    },
    facingRad,
    rightVec
  };
}

function emptyOrderCounts(maxOrder) {
  const counts = [];
  for (let order = 1; order <= maxOrder; order++) {
    counts.push({ order, count: 0 });
  }
  return counts;
}

function tallyByOrder(paths) {
  const counts = new Map();
  for (const path of paths) {
    if (path.order > 0) counts.set(path.order, (counts.get(path.order) || 0) + 1);
  }
  return counts;
}

/**
 * Aggregate reflection statistics for both speakers to the listener center
 * and, separately, to each ear.
 */
export function computeReflectionSummary(roomInput, options = {}) {
  const room = normalizeRoomState(roomInput);
  const opts = options && typeof options === 'object' ? options : {};
  const maxOrder = resolveOrder(opts.maxOrder, room.reflectionOrder);
  const maxTimeSec = resolveTime(
    opts.maxTimeSec,
    room.maxReflectionTimeMs / 1000
  );
  const soundSpeed = resolveTime(opts.soundSpeed, speedOfSound(room.temperatureC));
  const enumerateOptions = { maxOrder, maxTimeSec, soundSpeed };

  const listenerCenter = {
    x: room.listener.x,
    y: room.listener.y,
    z: EAR_HEIGHT_M
  };
  const ears = earPositions(room);

  const totalByOrderMap = new Map();
  const speakerSummaries = [];
  let totalPaths = 0;
  let totalReflections = 0;

  for (let index = 0; index < room.speakers.length; index++) {
    const speaker = room.speakers[index];
    const source = { x: speaker.x, y: speaker.y, z: SPEAKER_HEIGHT_M };
    const paths = enumerateImageSources(room, source, listenerCenter, enumerateOptions);

    const direct = paths.find((path) => path.order === 0);
    const directDistanceM = direct ? direct.distanceM : Math.hypot(
      listenerCenter.x - source.x,
      listenerCenter.y - source.y,
      listenerCenter.z - source.z
    );
    const directDelayMs = direct
      ? direct.delayMs
      : (directDistanceM / soundSpeed) * 1000;

    const orderMap = tallyByOrder(paths);
    const byOrder = emptyOrderCounts(maxOrder).map((entry) => ({
      order: entry.order,
      count: orderMap.get(entry.order) || 0
    }));
    for (const entry of byOrder) {
      totalByOrderMap.set(entry.order, (totalByOrderMap.get(entry.order) || 0) + entry.count);
    }

    const reflectionPaths = paths.filter((path) => path.order > 0);
    const nearestReflection = reflectionPaths.length > 0 ? reflectionPaths[0] : null;
    const reflectionCount = reflectionPaths.length;

    speakerSummaries.push({
      index,
      directDistanceM,
      directDelayMs,
      pathCount: paths.length,
      reflectionCount,
      byOrder,
      nearestReflectionMs: nearestReflection ? nearestReflection.delayMs : null
    });

    totalPaths += paths.length;
    totalReflections += reflectionCount;
  }

  const byOrder = emptyOrderCounts(maxOrder).map((entry) => ({
    order: entry.order,
    count: totalByOrderMap.get(entry.order) || 0
  }));

  const earSummary = (receiver) => {
    let pathCount = 0;
    let reflectionCount = 0;
    for (const speaker of room.speakers) {
      const source = { x: speaker.x, y: speaker.y, z: SPEAKER_HEIGHT_M };
      const paths = enumerateImageSources(room, source, receiver, enumerateOptions);
      pathCount += paths.length;
      reflectionCount += paths.filter((path) => path.order > 0).length;
    }
    return { pathCount, reflectionCount };
  };

  return {
    maxOrder,
    maxTimeSec,
    totalPaths,
    totalReflections,
    byOrder,
    speakers: speakerSummaries,
    ears: {
      left: earSummary(ears.left),
      right: earSummary(ears.right)
    }
  };
}
