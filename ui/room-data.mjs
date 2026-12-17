/*
 * Equalizer APO Studio room data and pure acoustic calculations.
 * No DOM or Node-only APIs: this module is shared by the browser UI and the
 * local server. All values are deterministic and finite for any input.
 */

const MIN_TEMPERATURE_C = 0;
const MAX_TEMPERATURE_C = 40;
const DEFAULT_TEMPERATURE_C = 20;
export const MIN_ROOM_DIMENSION_M = 1.5;
export const MAX_ROOM_DIMENSION_M = 20;
export const MIN_ROOM_HEIGHT_M = 1.5;
export const MAX_ROOM_HEIGHT_M = 6;
const MIN_REFLECTION_ORDER = 0;
const MAX_REFLECTION_ORDER = 6;
const DEFAULT_REFLECTION_ORDER = 4;
const MIN_REFLECTION_TIME_MS = 20;
const MAX_REFLECTION_TIME_MS = 1000;
const DEFAULT_REFLECTION_TIME_MS = 250;
const MIN_ABSORPTION = 0.001;
const MAX_ABSORPTION = 0.99;
const DEFAULT_FREQUENCY_HZ = 1000;
const MIN_EAR_CURVE_HZ = 20;
const MAX_EAR_CURVE_HZ = 20000;
const DEFAULT_EAR_CURVE_POINTS = 96;

export const HEAD_WIDTH_M = 0.155;
export const EAR_TO_EAR_M = 0.175;
export const HEAD_RADIUS_M = 0.0875;
export const EAR_CANAL_LENGTH_M = 0.025;
export const EAR_HEIGHT_M = 1.2;
export const SPEAKER_HEIGHT_M = 1.2;
export const BAND_CENTERS_HZ = Object.freeze([125, 250, 500, 1000, 2000, 4000, 8000]);

function clamp(value, min, max) {
  return Math.min(max, Math.max(min, value));
}

function toFiniteNumber(value, fallback) {
  if (typeof value === 'number') {
    return Number.isFinite(value) ? value : fallback;
  }
  if (typeof value === 'string' && value.trim() !== '') {
    const parsed = Number(value);
    return Number.isFinite(parsed) ? parsed : fallback;
  }
  return fallback;
}

function clampNumber(value, min, max, fallback) {
  const number = toFiniteNumber(value, fallback);
  return clamp(number, min, max);
}

function cleanZero(value) {
  return Object.is(value, -0) ? 0 : value;
}

function isPlainObject(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value);
}

function deepFreeze(value) {
  if (value === null || typeof value !== 'object') return value;
  Object.freeze(value);
  for (const key of Object.keys(value)) {
    deepFreeze(value[key]);
  }
  return value;
}

/**
 * Speed of sound in dry air using the common linearised ideal-gas approximation:
 * c = 331.3 * sqrt(1 + T_C / 273.15) m/s. Temperature is clamped to 0..40 C.
 */
export function speedOfSound(tempC = DEFAULT_TEMPERATURE_C) {
  const temperature = clampNumber(tempC, MIN_TEMPERATURE_C, MAX_TEMPERATURE_C, DEFAULT_TEMPERATURE_C);
  return 331.3 * Math.sqrt(1 + temperature / 273.15);
}

export const SPEED_OF_SOUND_DRY_20C = speedOfSound(20);

/*
 * Absorption coefficients for octave bands 125 Hz .. 8 kHz.
 * Values are rounded, published-style typical data for each surface type.
 */
const MATERIAL_DEFINITIONS = [
  ['drywall', 'Drywall (gypsum board)', [0.29, 0.10, 0.05, 0.04, 0.07, 0.09, 0.09]],
  ['plaster', 'Plaster on masonry', [0.02, 0.02, 0.03, 0.04, 0.05, 0.06, 0.07]],
  ['wood', 'Wood paneling', [0.28, 0.22, 0.17, 0.09, 0.10, 0.11, 0.10]],
  ['glass', 'Window glass', [0.35, 0.25, 0.18, 0.12, 0.07, 0.04, 0.03]],
  ['concrete', 'Bare concrete', [0.01, 0.01, 0.02, 0.02, 0.02, 0.03, 0.03]],
  ['carpet', 'Heavy carpet on concrete', [0.08, 0.24, 0.57, 0.69, 0.71, 0.73, 0.73]],
  ['hardwood', 'Hardwood floor', [0.15, 0.11, 0.10, 0.07, 0.06, 0.07, 0.07]],
  ['tile', 'Glazed ceramic tile', [0.01, 0.01, 0.01, 0.01, 0.02, 0.02, 0.02]],
  ['acousticPanel', 'Acoustic panel (fibrous absorber)', [0.20, 0.55, 0.85, 0.95, 0.97, 0.95, 0.90]]
];

const materials = {};
for (const [id, label, absorption] of MATERIAL_DEFINITIONS) {
  materials[id] = {
    id,
    label,
    category: 'general',
    absorption: Object.freeze(absorption.slice())
  };
}

export const MATERIALS = deepFreeze(materials);

function resolveMaterial(materialId) {
  if (typeof materialId === 'string' && Object.prototype.hasOwnProperty.call(MATERIALS, materialId)) {
    return MATERIALS[materialId];
  }
  return MATERIALS.drywall;
}

/**
 * Interpolated absorption coefficient for a material at an arbitrary frequency.
 * Bands are octave spaced, so linear interpolation against log2(frequency) is
 * equivalent to linear interpolation over log-frequency. Unknown materials fall
 * back to drywall; the result is clamped to 0.001..0.99.
 */
export function absorptionAtFrequency(materialId, frequencyHz) {
  const material = resolveMaterial(materialId);
  const coefficients = material.absorption;
  let frequency = toFiniteNumber(frequencyHz, DEFAULT_FREQUENCY_HZ);
  if (frequency <= 0) frequency = DEFAULT_FREQUENCY_HZ;

  const firstHz = BAND_CENTERS_HZ[0];
  const lastHz = BAND_CENTERS_HZ[BAND_CENTERS_HZ.length - 1];
  const centerIndex = BAND_CENTERS_HZ.indexOf(frequency);
  let absorption;
  if (centerIndex !== -1) {
    absorption = coefficients[centerIndex];
  } else if (frequency <= firstHz) {
    absorption = coefficients[0];
  } else if (frequency >= lastHz) {
    absorption = coefficients[coefficients.length - 1];
  } else {
    absorption = coefficients[coefficients.length - 1];
    for (let index = 0; index < BAND_CENTERS_HZ.length - 1; index += 1) {
      const lowHz = BAND_CENTERS_HZ[index];
      const highHz = BAND_CENTERS_HZ[index + 1];
      if (frequency <= highHz) {
        const t = clamp(Math.log(frequency / lowHz) / Math.log(highHz / lowHz), 0, 1);
        absorption = coefficients[index] + (coefficients[index + 1] - coefficients[index]) * t;
        break;
      }
    }
  }
  return clamp(absorption, MIN_ABSORPTION, MAX_ABSORPTION);
}

function modalGainDb(frequencyHz, centerHz, q, peakGainDb) {
  const ratio = frequencyHz / centerHz - centerHz / frequencyHz;
  return peakGainDb / (1 + (q * ratio) * (q * ratio));
}

export function earResonanceCurve(points = DEFAULT_EAR_CURVE_POINTS, tempC = DEFAULT_TEMPERATURE_C) {
  const requestedPoints = toFiniteNumber(points, DEFAULT_EAR_CURVE_POINTS);
  const count = requestedPoints > 0
    ? clamp(Math.round(requestedPoints), 1, 4096)
    : DEFAULT_EAR_CURVE_POINTS;

  const c = speedOfSound(tempC);
  const quarterWaveHz = c / (4 * EAR_CANAL_LENGTH_M);

  /*
   * Approximate outer-ear transfer model for visualisation, not a measured
   * HRTF. The dominant mode is the ear-canal quarter-wave resonance; broader
   * concha and pinna modes add colouration at higher frequencies. Resonant
   * magnitudes are summed as dB contributions with Lorentzian shapes.
   */
  const peaks = [
    {
      frequencyHz: quarterWaveHz,
      q: 2.0,
      gainDb: 10.5,
      label: 'Ear canal quarter-wave'
    },
    {
      frequencyHz: 4800,
      q: 2.4,
      gainDb: 4.5,
      label: 'Concha resonance'
    },
    {
      frequencyHz: 8200,
      q: 1.8,
      gainDb: 2.5,
      label: 'Pinna resonance'
    }
  ];

  const frequencies = new Array(count);
  const gainDb = new Array(count);
  for (let index = 0; index < count; index += 1) {
    const t = count === 1 ? 0 : index / (count - 1);
    const frequency = MIN_EAR_CURVE_HZ * Math.pow(MAX_EAR_CURVE_HZ / MIN_EAR_CURVE_HZ, t);
    frequencies[index] = frequency;

    let gain = 0;
    for (const peak of peaks) {
      gain += modalGainDb(frequency, peak.frequencyHz, peak.q, peak.gainDb);
    }
    if (frequency > 12000) {
      gain -= 4 * Math.log2(frequency / 12000);
    }
    gainDb[index] = clamp(gain, -24, 18);
  }

  return {
    frequencies,
    gainDb,
    peaks: peaks.map((peak) => ({ ...peak })),
    quarterWaveHz
  };
}

export const DEFAULT_ROOM_STATE = deepFreeze({
  version: 1,
  width: 5.0,
  depth: 4.0,
  height: 2.7,
  temperatureC: 20,
  wallMaterial: 'drywall',
  floorMaterial: 'carpet',
  ceilingMaterial: 'plaster',
  reflectionOrder: 4,
  maxReflectionTimeMs: 250,
  listener: { x: 2.5, y: 2.0, facingDeg: 0 },
  speakers: [
    { x: 1.25, y: 1.0, gainDb: 0, polarity: 1 },
    { x: 3.75, y: 1.0, gainDb: 0, polarity: 1 }
  ]
});

function normalizeMaterial(value, fallbackId) {
  return typeof value === 'string' && Object.prototype.hasOwnProperty.call(MATERIALS, value)
    ? value
    : fallbackId;
}

function normalizeFacingDeg(value) {
  const degrees = toFiniteNumber(value, 0);
  const wrapped = ((degrees % 360) + 360) % 360;
  return cleanZero(wrapped);
}

/**
 * Default listener and speaker placement for a room of the given width and
 * depth: the listener sits at the room centre and the two speakers are placed
 * symmetrically in front of it, equidistant from the listener.
 */
export function defaultRoomPositions(widthInput, depthInput) {
  const width = clampNumber(widthInput, MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M, DEFAULT_ROOM_STATE.width);
  const depth = clampNumber(depthInput, MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M, DEFAULT_ROOM_STATE.depth);
  return {
    listener: { x: width / 2, y: depth / 2 },
    speakers: [
      { x: width * 0.25, y: depth * 0.25 },
      { x: width * 0.75, y: depth * 0.25 }
    ]
  };
}

function normalizeSpeaker(raw, index, width, depth) {
  const source = isPlainObject(raw) ? raw : {};
  const fallback = defaultRoomPositions(width, depth).speakers[index] || { x: width / 2, y: depth / 4 };
  const polarityValue = toFiniteNumber(source.polarity, 1);
  return {
    x: clampNumber(source.x, 0, width, fallback.x),
    y: clampNumber(source.y, 0, depth, fallback.y),
    gainDb: cleanZero(clampNumber(source.gainDb, -24, 24, 0)),
    polarity: polarityValue === -1 ? -1 : 1
  };
}

/**
 * Normalise any room input (including malformed or partial values) into the
 * canonical room object. Never throws; non-object input yields the defaults.
 */
export function normalizeRoomState(input = {}) {
  const source = isPlainObject(input) ? input : {};

  const width = clampNumber(source.width, MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M, DEFAULT_ROOM_STATE.width);
  const depth = clampNumber(source.depth, MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M, DEFAULT_ROOM_STATE.depth);
  const height = clampNumber(source.height, MIN_ROOM_HEIGHT_M, MAX_ROOM_HEIGHT_M, DEFAULT_ROOM_STATE.height);
  const temperatureC = clampNumber(
    source.temperatureC,
    MIN_TEMPERATURE_C,
    MAX_TEMPERATURE_C,
    DEFAULT_ROOM_STATE.temperatureC
  );
  const wallMaterial = normalizeMaterial(source.wallMaterial, DEFAULT_ROOM_STATE.wallMaterial);
  const floorMaterial = normalizeMaterial(source.floorMaterial, DEFAULT_ROOM_STATE.floorMaterial);
  const ceilingMaterial = normalizeMaterial(source.ceilingMaterial, DEFAULT_ROOM_STATE.ceilingMaterial);

  const orderValue = toFiniteNumber(source.reflectionOrder, DEFAULT_ROOM_STATE.reflectionOrder);
  const reflectionOrder = clamp(Math.round(orderValue), MIN_REFLECTION_ORDER, MAX_REFLECTION_ORDER);
  const maxReflectionTimeMs = clampNumber(
    source.maxReflectionTimeMs,
    MIN_REFLECTION_TIME_MS,
    MAX_REFLECTION_TIME_MS,
    DEFAULT_ROOM_STATE.maxReflectionTimeMs
  );

  const listenerSource = isPlainObject(source.listener) ? source.listener : {};
  const defaultPositions = defaultRoomPositions(width, depth);
  const listener = {
    x: clampNumber(listenerSource.x, 0, width, defaultPositions.listener.x),
    y: clampNumber(listenerSource.y, 0, depth, defaultPositions.listener.y),
    facingDeg: normalizeFacingDeg(listenerSource.facingDeg)
  };

  const speakerSource = Array.isArray(source.speakers) ? source.speakers : [];
  const speakers = [
    normalizeSpeaker(speakerSource[0], 0, width, depth),
    normalizeSpeaker(speakerSource[1], 1, width, depth)
  ];

  return {
    version: 1,
    width,
    depth,
    height,
    temperatureC,
    wallMaterial,
    floorMaterial,
    ceilingMaterial,
    reflectionOrder,
    maxReflectionTimeMs,
    listener,
    speakers
  };
}

/**
 * Pure room acoustic metrics using area-weighted absorption per octave band.
 * Sabine and Eyring RT60 are reported for comparison; reflection counts use
 * the Sabine decay as specified by the room simulator model.
 */
export function computeRoomMetrics(roomInput) {
  const room = normalizeRoomState(roomInput);
  const soundSpeed = speedOfSound(room.temperatureC);
  const volumeM3 = room.width * room.depth * room.height;
  const wallAreaM2 = 2 * (room.width + room.depth) * room.height;
  const floorAreaM2 = room.width * room.depth;
  const ceilingAreaM2 = floorAreaM2;
  const surfaceAreaM2 = wallAreaM2 + floorAreaM2 + ceilingAreaM2;
  const meanFreePathM = 4 * volumeM3 / surfaceAreaM2;
  const reflectionRatePerSec = soundSpeed / meanFreePathM;
  const sabineNumerator = 24 * Math.LN10 * volumeM3;

  const bands = BAND_CENTERS_HZ.map((frequencyHz) => {
    const wallAbsorption = absorptionAtFrequency(room.wallMaterial, frequencyHz);
    const floorAbsorption = absorptionAtFrequency(room.floorMaterial, frequencyHz);
    const ceilingAbsorption = absorptionAtFrequency(room.ceilingMaterial, frequencyHz);
    const weighted = (
      wallAreaM2 * wallAbsorption +
      floorAreaM2 * floorAbsorption +
      ceilingAreaM2 * ceilingAbsorption
    ) / surfaceAreaM2;
    const absorption = clamp(weighted, MIN_ABSORPTION, MAX_ABSORPTION);
    const reflectionCoefficient = Math.sqrt(1 - absorption);
    const rt60Sabine = sabineNumerator / (soundSpeed * surfaceAreaM2 * absorption);
    const eyringDenominator = -soundSpeed * surfaceAreaM2 * Math.log(1 - absorption);
    const rt60Eyring = sabineNumerator / eyringDenominator;
    const decayDbPerSec = 60 / rt60Sabine;
    const reflectionsBefore60Db = reflectionRatePerSec * rt60Sabine;

    return {
      frequencyHz,
      absorption,
      reflectionCoefficient,
      rt60Sabine,
      rt60Eyring,
      decayDbPerSec,
      reflectionRatePerSec,
      reflectionsBefore60Db
    };
  });

  const midBand = bands.find((band) => band.frequencyHz === 1000) || bands[Math.floor(bands.length / 2)];
  const schroederHz = 2000 * Math.sqrt(midBand.rt60Sabine / volumeM3);

  return {
    soundSpeed,
    temperatureC: room.temperatureC,
    headWidthM: HEAD_WIDTH_M,
    earToEarM: EAR_TO_EAR_M,
    earCanalLengthM: EAR_CANAL_LENGTH_M,
    volumeM3,
    surfaceAreaM2,
    meanFreePathM,
    bands,
    reflectionRatePerSec,
    schroederHz
  };
}
