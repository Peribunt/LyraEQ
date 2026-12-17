/*
 * Equalizer APO Studio room configuration generator.
 * Builds a discrete multi-channel room simulation with Copy, Channel, Delay
 * and GraphicEQ commands. Pure ESM and deterministic.
 */

import {
  SPEAKER_HEIGHT_M,
  absorptionAtFrequency,
  earResonanceCurve,
  normalizeRoomState
} from './room-data.mjs';
import { earPositions, enumerateImageSources } from './room-acoustics.mjs';

const DEFAULT_MAX_PATHS_PER_EAR = 12;
const MIN_PATHS_PER_EAR = 1;
const MAX_PATHS_PER_EAR = 24;
const EQ_POINTS = 48;
const MATERIAL_ATTENUATION_HZ = 1000;
const CHANNEL_BATCH_SIZE = 8;
const MIX_CHUNK_TERMS = 12;
const MAX_DELAY_MS = 10000;
const MONO_SOURCE_NAME = 'RMONO';

function clampNumber(value, min, max, fallback) {
  const number = Number(value);
  return Number.isFinite(number) ? Math.min(max, Math.max(min, number)) : fallback;
}

function fixed(value, digits) {
  const number = Number(value);
  const safe = Number.isFinite(number) ? number : 0;
  const rounded = Number(safe.toFixed(digits));
  return (Object.is(rounded, -0) ? 0 : rounded).toFixed(digits);
}

function reflectionMagnitude(materialId) {
  const absorption = clampNumber(
    absorptionAtFrequency(materialId, MATERIAL_ATTENUATION_HZ),
    0.001,
    0.99,
    0.2
  );
  return Math.sqrt(1 - absorption);
}

function speakerAmplitude(speaker) {
  const gainDb = clampNumber(speaker && speaker.gainDb, -24, 24, 0);
  const gain = Math.pow(10, gainDb / 20);
  const polarity = speaker && Number(speaker.polarity) < 0 ? -1 : 1;
  return gain * polarity;
}

function reflectionAttenuation(path, coefficients) {
  const hits = path && path.hits && typeof path.hits === 'object' ? path.hits : {};
  const wallHits = Math.max(0, Math.round(clampNumber(hits.wall, 0, 64, 0)));
  const floorHits = Math.max(0, Math.round(clampNumber(hits.floor, 0, 64, 0)));
  const ceilingHits = Math.max(0, Math.round(clampNumber(hits.ceiling, 0, 64, 0)));
  return Math.pow(coefficients.wall, wallHits)
    * Math.pow(coefficients.floor, floorHits)
    * Math.pow(coefficients.ceiling, ceilingHits);
}

function virtualChannelName(speakerIndex, pathIndex, earLabel) {
  const pathPart = pathIndex.toString(36).toUpperCase().padStart(2, '0');
  return `V${speakerIndex}${pathPart}${earLabel}`;
}

function comparePaths(a, b) {
  if (a.delayMs !== b.delayMs) return a.delayMs - b.delayMs;
  if (a.order !== b.order) return a.order - b.order;
  if (a.distanceM !== b.distanceM) return a.distanceM - b.distanceM;
  return 0;
}

function chunkList(items, size) {
  const chunks = [];
  for (let index = 0; index < items.length; index += size) {
    chunks.push(items.slice(index, index + size));
  }
  return chunks;
}

function mixLines(target, terms) {
  if (terms.length === 0) return [`Copy: ${target}=0.0`];
  const lines = [];
  const chunks = chunkList(terms, MIX_CHUNK_TERMS);
  for (let index = 0; index < chunks.length; index += 1) {
    const part = chunks[index].join('+');
    if (index === 0) {
      lines.push(`Copy: ${target}=${part}`);
    } else {
      lines.push(`Copy: ${target}=${target}+${part}`);
    }
  }
  return lines;
}

/**
 * Generate an Equalizer APO configuration snippet for discrete room
 * simulation. The snippet expects a stereo L/R input and replaces L/R with
 * delayed, attenuated early-path copies distributed across virtual channels.
 */
export function generateRoomApoConfig(roomInput, options = {}) {
  const room = normalizeRoomState(roomInput);
  const opts = options && typeof options === 'object' ? options : {};
  const maxPathsPerEar = Math.round(clampNumber(
    opts.maxPathsPerEar,
    MIN_PATHS_PER_EAR,
    MAX_PATHS_PER_EAR,
    DEFAULT_MAX_PATHS_PER_EAR
  ));
  const includeEarEq = !(opts.includeEarEq === false);

  const ears = earPositions(room);
  const earDefs = [
    { label: 'L', position: ears.left },
    { label: 'R', position: ears.right }
  ];
  const coefficients = {
    wall: reflectionMagnitude(room.wallMaterial),
    floor: reflectionMagnitude(room.floorMaterial),
    ceiling: reflectionMagnitude(room.ceilingMaterial)
  };
  const maxTimeSec = room.maxReflectionTimeMs / 1000;
  const entries = [];

  for (let speakerIndex = 0; speakerIndex < 2; speakerIndex += 1) {
    const speaker = room.speakers[speakerIndex];
    const source = { x: speaker.x, y: speaker.y, z: SPEAKER_HEIGHT_M };
    const speakerGain = speakerAmplitude(speaker);

    for (const ear of earDefs) {
      const paths = enumerateImageSources(room, source, ear.position, {
        maxOrder: room.reflectionOrder,
        maxTimeSec
      })
        .filter((path) => path && Number.isFinite(Number(path.delayMs)) && Number.isFinite(Number(path.distanceM)))
        .sort(comparePaths)
        .slice(0, maxPathsPerEar);

      for (let pathIndex = 0; pathIndex < paths.length; pathIndex += 1) {
        const path = paths[pathIndex];
        const distanceM = Math.max(0.05, Number(path.distanceM));
        const delayMs = clampNumber(path.delayMs, 0, MAX_DELAY_MS, 0);
        const rawAmplitude = speakerGain
          * (1 / distanceM)
          * reflectionAttenuation(path, coefficients);
        if (!Number.isFinite(rawAmplitude)) continue;

        entries.push({
          name: virtualChannelName(speakerIndex, pathIndex, ear.label),
          speakerIndex,
          pathIndex,
          order: Number.isFinite(Number(path.order)) ? Math.max(0, Math.round(Number(path.order))) : 0,
          ear: ear.label,
          delayMs,
          rawAmplitude
        });
      }
    }
  }

  // Bound the summed mix magnitude so the output has headroom. Scaling all
  // channels by one common factor preserves relative geometry, material
  // reflection attenuation and speaker polarity/gain.
  let totalMagnitude = 0;
  for (const entry of entries) totalMagnitude += Math.abs(entry.rawAmplitude);
  const mixScale = Number.isFinite(totalMagnitude) && totalMagnitude > 0.9
    ? 0.9 / totalMagnitude
    : 1;
  for (const entry of entries) {
    const amplitude = entry.rawAmplitude * mixScale;
    entry.amplitude = Number.isFinite(amplitude) ? amplitude : 0;
  }

  const lines = [];
  lines.push('# Discrete room simulation for Equalizer APO');
  lines.push(
    `# Room ${fixed(room.width, 2)} x ${fixed(room.depth, 2)} x ${fixed(room.height, 2)} m, `
    + `temp ${fixed(room.temperatureC, 1)} C, order ${room.reflectionOrder}, `
    + `max time ${fixed(room.maxReflectionTimeMs, 0)} ms`
  );
  lines.push(
    `# Surfaces: wall ${room.wallMaterial}, floor ${room.floorMaterial}, `
    + `ceiling ${room.ceilingMaterial}`
  );
  lines.push(
    `# Virtual channels: 2 speakers x up to ${maxPathsPerEar} paths x 2 ears = ${entries.length}`
  );
  lines.push('# Channel map: name, speaker (A=1, B=2), path, order, ear, delay, mix amplitude');
  for (const entry of entries) {
    lines.push(
      `# ${entry.name} spk=${entry.speakerIndex + 1} path=${entry.pathIndex} `
      + `order=${entry.order} ear=${entry.ear} `
      + `delay=${fixed(entry.delayMs, 3)}ms amp=${fixed(entry.amplitude, 6)}`
    );
  }

  lines.push('# Derive a mono room source from the stereo input.');
  lines.push(`Copy: ${MONO_SOURCE_NAME}=0.5*L+0.5*R`);
  lines.push('# Replicate the mono source into discrete virtual channels.');
  for (const batch of chunkList(entries, CHANNEL_BATCH_SIZE)) {
    lines.push(`Copy: ${batch.map((entry) => `${entry.name}=${MONO_SOURCE_NAME}`).join(' ')}`);
  }

  lines.push('# Per-channel propagation delay.');
  for (const entry of entries) {
    lines.push(`Channel: ${entry.name}`);
    lines.push(`Delay: ${fixed(entry.delayMs, 3)} ms`);
  }

  lines.push('# Mix virtual channels into the stereo output with gain and polarity.');
  const termsByEar = { L: [], R: [] };
  for (const entry of entries) {
    termsByEar[entry.ear].push(`${fixed(entry.amplitude, 6)}*${entry.name}`);
  }
  for (const earLabel of ['L', 'R']) {
    for (const line of mixLines(earLabel, termsByEar[earLabel])) {
      lines.push(line);
    }
  }

  if (includeEarEq) {
    const curve = earResonanceCurve(EQ_POINTS, room.temperatureC);
    const frequencies = curve && Array.isArray(curve.frequencies) ? curve.frequencies : [];
    const gains = curve && Array.isArray(curve.gainDb) ? curve.gainDb : [];
    const count = Math.min(frequencies.length, gains.length);
    const pairs = [];
    for (let index = 0; index < count; index += 1) {
      const frequency = Number(frequencies[index]);
      const gain = Number(gains[index]);
      if (!Number.isFinite(frequency) || frequency <= 0 || !Number.isFinite(gain)) continue;
      pairs.push(`${fixed(frequency, 2)} ${fixed(clampNumber(gain, -24, 24, 0), 2)}`);
    }
    if (pairs.length >= 2) {
      lines.push('# Approximate ear resonance applied to the final stereo output.');
      lines.push('Channel: L R');
      lines.push(`GraphicEQ: ${pairs.join('; ')}`);
    }
  }

  return `${lines.join('\r\n')}\r\n`;
}

function normalizeBrirFiles(brirFilesByRate) {
  const entries = [];
  if (brirFilesByRate instanceof Map) {
    for (const [rate, filePath] of brirFilesByRate.entries()) {
      entries.push([Number(rate), String(filePath || '')]);
    }
  } else if (brirFilesByRate && typeof brirFilesByRate === 'object') {
    for (const key of Object.keys(brirFilesByRate)) {
      entries.push([Number(key), String(brirFilesByRate[key] || '')]);
    }
  }
  return entries
    .filter(([rate, filePath]) => Number.isFinite(rate) && rate > 0 && filePath.length > 0)
    .sort((a, b) => a[0] - b[0]);
}

/**
 * Generate the accurate virtual-room circuit for Equalizer APO: stereo L/R
 * drive virtual speakers A/B, each through a four-channel room BRIR
 * convolution (speaker A -> left/right ear, speaker B -> left/right ear).
 * The BRIRs contain full early reflections plus the frequency-dependent
 * diffuse room tail, so the output echoes and decays like a real room rather
 * than behaving as a simple delay/crossfeed network.
 *
 * `brirFilesByRate` maps sample rate (e.g. 48000 or '48000') to the absolute
 * path of a 4-channel float WAV in the channel order above. Equalizer APO
 * picks the branch matching the device sample rate via If/ElseIf.
 */
export function generateRoomBrirApoConfig(roomInput, brirFilesByRate, options = {}) {
  const room = normalizeRoomState(roomInput);
  const files = normalizeBrirFiles(brirFilesByRate);
  if (files.length === 0) {
    throw new TypeError('generateRoomBrirApoConfig requires at least one sample-rate BRIR WAV path');
  }
  const opts = options && typeof options === 'object' ? options : {};
  const maxPathsPerEar = Math.round(clampNumber(
    opts.maxPathsPerEar,
    MIN_PATHS_PER_EAR,
    MAX_PATHS_PER_EAR,
    DEFAULT_MAX_PATHS_PER_EAR
  ));

  const lines = [];
  lines.push('# Virtual room circuit for Equalizer APO (discrete speaker/path/ear BRIR convolution)');
  lines.push(
    `# Room ${fixed(room.width, 2)} x ${fixed(room.depth, 2)} x ${fixed(room.height, 2)} m, `
    + `temp ${fixed(room.temperatureC, 1)} C, order ${room.reflectionOrder}, `
    + `max time ${fixed(room.maxReflectionTimeMs, 0)} ms`
  );
  lines.push(
    `# Surfaces: wall ${room.wallMaterial}, floor ${room.floorMaterial}, `
    + `ceiling ${room.ceilingMaterial}`
  );
  lines.push(
    `# BRIR: 4-channel float WAV (A->L ear, A->R ear, B->L ear, B->R ear); `
    + `up to ${maxPathsPerEar} early paths/ear plus per-band RT60 diffuse tail`
  );
  lines.push('# Stereo input L drives virtual speaker A; R drives virtual speaker B.');
  lines.push('# Channel order: virtual speaker path -> ear convolution -> binaural L/R mix.');

  files.forEach(([rate, filePath], index) => {
    const base = `R${index}`;
    const prefix = index === 0 ? 'If:' : 'ElseIf:';
    lines.push(`${prefix} sampleRate == ${Math.round(rate)}`);
    lines.push(`Copy: ${base}A1L=L ${base}A1R=L ${base}B2L=R ${base}B2R=R`);
    lines.push(`Channel: ${base}A1L ${base}A1R ${base}B2L ${base}B2R`);
    lines.push(`Convolution: ${filePath}`);
    lines.push(`Copy: L=${base}A1L+${base}B2L R=${base}A1R+${base}B2R`);
  });
  lines.push('EndIf:');
  return `${lines.join('\r\n')}\r\n`;
}
