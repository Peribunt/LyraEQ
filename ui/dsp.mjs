/*
 * Equalizer APO Studio shared DSP/configuration engine.
 * The coefficient and magnitude calculations mirror BiQuad.cpp so the preview
 * describes the filters Equalizer APO will actually create.
 */

export const FILTER_TYPES = Object.freeze(['PK', 'LSC', 'HSC', 'LPQ', 'HPQ', 'BP', 'NO', 'AP']);
export const GAIN_TYPES = new Set(['PK', 'LSC', 'HSC']);
export const MIN_FREQUENCY = 20;
export const MAX_FREQUENCY = 20000;
export const DEFAULT_SAMPLE_RATE = 48000;

const TYPE_TO_KIND = {
  PK: 'PEAKING', LSC: 'LOW_SHELF', HSC: 'HIGH_SHELF',
  LPQ: 'LOW_PASS', HPQ: 'HIGH_PASS', BP: 'BAND_PASS',
  NO: 'NOTCH', AP: 'ALL_PASS'
};

function clampNumber(value, min, max, fallback) {
  const number = Number(value);
  return Number.isFinite(number) ? Math.min(max, Math.max(min, number)) : fallback;
}

export function normalizeState(input = {}) {
  if (!input || typeof input !== 'object' || Array.isArray(input)) {
    throw new TypeError('State must be an object');
  }
  const bands = Array.isArray(input.bands) ? input.bands : [];
  const ids = new Set();
  return {
    version: 1,
    preamp: clampNumber(input.preamp, -60, 60, 0),
    bypass: input.bypass === true,
    range: [12, 24, 48].includes(Number(input.range)) ? Number(input.range) : 12,
    bands: bands.map((band) => normalizeBand(band, ids))
  };
}

function normalizeBand(band, ids) {
  if (!band || typeof band !== 'object' || Array.isArray(band)) {
    throw new TypeError('Each band must be an object');
  }
  if (!FILTER_TYPES.includes(band.type)) {
    throw new TypeError(`Unsupported filter type: ${band.type}`);
  }
  let id = typeof band.id === 'string' && band.id.length > 0 && band.id.length <= 128
    ? band.id : crypto.randomUUID();
  while (ids.has(id)) id = crypto.randomUUID();
  ids.add(id);
  return {
    id,
    type: band.type,
    frequency: clampNumber(band.frequency, MIN_FREQUENCY, MAX_FREQUENCY, 1000),
    gain: clampNumber(band.gain, -60, 60, 0),
    q: clampNumber(band.q, 0.01, 100, 1),
    enabled: band.enabled !== false
  };
}

function fixed(value, digits) {
  const rounded = Number(value.toFixed(digits));
  return Object.is(rounded, -0) ? (0).toFixed(digits) : rounded.toFixed(digits);
}

export function generateConfig(state) {
  const lines = [
    '# Equalizer APO Studio',
    '# Generated file. Manual edits may be replaced by the Studio.',
    '# One-time pre-Studio backup suffix: .eapo-studio-backup'
  ];
  if (!state || state.bypass) {
    lines.push('# Studio bypass is ON: audio passes without Studio filters or preamp.');
    return `${lines.join('\r\n')}\r\n`;
  }
  lines.push(`Preamp: ${fixed(state.preamp || 0, 2)} dB`);
  for (const band of state.bands || []) {
    if (!band.enabled) continue;
    const frequency = fixed(band.frequency, 2);
    const q = fixed(band.q, 3);
    if (GAIN_TYPES.has(band.type)) {
      lines.push(`Filter: ON ${band.type} Fc ${frequency} Hz Gain ${fixed(band.gain, 2)} dB Q ${q}`);
    } else {
      lines.push(`Filter: ON ${band.type} Fc ${frequency} Hz Q ${q}`);
    }
  }
  return `${lines.join('\r\n')}\r\n`;
}

/** Return normalized RBJ biquad coefficients, using the same Q semantics as LSC/HSC. */
export function biquadCoefficients(band, sampleRate = DEFAULT_SAMPLE_RATE) {
  const kind = TYPE_TO_KIND[band.type];
  if (!kind) throw new TypeError(`Unsupported filter type: ${band.type}`);
  if (!(sampleRate > 0) || !(band.frequency > 0) || !(band.q > 0)) {
    throw new TypeError('Sample rate, frequency and Q must be positive');
  }
  const shelf = kind === 'LOW_SHELF' || kind === 'HIGH_SHELF';
  const A = Math.pow(10, band.gain / (kind === 'PEAKING' || shelf ? 40 : 20));
  const omega = 2 * Math.PI * band.frequency / sampleRate;
  const sn = Math.sin(omega);
  const cs = Math.cos(omega);
  // LSC/HSC Q is passed to BiQuad as Q (isBandwidthOrS=false), not slope.
  const alpha = sn / (2 * band.q);
  const beta = 2 * Math.sqrt(A) * alpha;
  let b0; let b1; let b2; let a0; let a1; let a2;
  switch (kind) {
    case 'LOW_PASS':
      b0 = (1 - cs) / 2; b1 = 1 - cs; b2 = b0;
      a0 = 1 + alpha; a1 = -2 * cs; a2 = 1 - alpha;
      break;
    case 'HIGH_PASS':
      b0 = (1 + cs) / 2; b1 = -(1 + cs); b2 = b0;
      a0 = 1 + alpha; a1 = -2 * cs; a2 = 1 - alpha;
      break;
    case 'BAND_PASS':
      b0 = alpha; b1 = 0; b2 = -alpha;
      a0 = 1 + alpha; a1 = -2 * cs; a2 = 1 - alpha;
      break;
    case 'NOTCH':
      b0 = 1; b1 = -2 * cs; b2 = 1;
      a0 = 1 + alpha; a1 = -2 * cs; a2 = 1 - alpha;
      break;
    case 'ALL_PASS':
      b0 = 1 - alpha; b1 = -2 * cs; b2 = 1 + alpha;
      a0 = 1 + alpha; a1 = -2 * cs; a2 = 1 - alpha;
      break;
    case 'PEAKING':
      b0 = 1 + alpha * A; b1 = -2 * cs; b2 = 1 - alpha * A;
      a0 = 1 + alpha / A; a1 = -2 * cs; a2 = 1 - alpha / A;
      break;
    case 'LOW_SHELF':
      b0 = A * ((A + 1) - (A - 1) * cs + beta);
      b1 = 2 * A * ((A - 1) - (A + 1) * cs);
      b2 = A * ((A + 1) - (A - 1) * cs - beta);
      a0 = (A + 1) + (A - 1) * cs + beta;
      a1 = -2 * ((A - 1) + (A + 1) * cs);
      a2 = (A + 1) + (A - 1) * cs - beta;
      break;
    case 'HIGH_SHELF':
      b0 = A * ((A + 1) + (A - 1) * cs + beta);
      b1 = -2 * A * ((A - 1) + (A + 1) * cs);
      b2 = A * ((A + 1) + (A - 1) * cs - beta);
      a0 = (A + 1) - (A - 1) * cs + beta;
      a1 = 2 * ((A - 1) - (A + 1) * cs);
      a2 = (A + 1) - (A - 1) * cs - beta;
      break;
  }
  return { b0: b0 / a0, b1: b1 / a0, b2: b2 / a0, a1: a1 / a0, a2: a2 / a0 };
}

/** Magnitude in dB, ported from BiQuad::gainAt (real arithmetic, no complex values). */
export function gainAt(coefficients, frequency, sampleRate = DEFAULT_SAMPLE_RATE) {
  const omega = 2 * Math.PI * frequency / sampleRate;
  const sn = Math.sin(omega / 2);
  const phi = sn * sn;
  const { b0, b1, b2, a1, a2 } = coefficients;
  const numerator = (b0 + b1 + b2) ** 2
    - 4 * (b0 * b1 + 4 * b0 * b2 + b1 * b2) * phi
    + 16 * b0 * b2 * phi * phi;
  const denominator = (1 + a1 + a2) ** 2
    - 4 * (a1 + 4 * a2 + a1 * a2) * phi
    + 16 * a2 * phi * phi;
  if (numerator <= 0 && denominator <= 0) return NaN;
  if (numerator <= 0) return -Infinity;
  if (denominator <= 0) return Infinity;
  return 10 * Math.log10(numerator) - 10 * Math.log10(denominator);
}

export function responseAt(band, frequency, sampleRate = DEFAULT_SAMPLE_RATE) {
  if (!band.enabled) return 0;
  return gainAt(biquadCoefficients(band, sampleRate), frequency, sampleRate);
}

/** Sum enabled bands and preamp on Equalizer APO's audible 20 Hz–20 kHz grid. */
export function responseCurve(state, sampleRate = DEFAULT_SAMPLE_RATE, points = 600) {
  if (!Number.isInteger(points) || points < 2 || points > 16384) {
    throw new RangeError('points must be an integer from 2 to 16384');
  }
  const result = new Float64Array(points);
  if (!state || state.bypass) return result;
  const coefficients = [];
  for (const band of state.bands || []) {
    if (band.enabled) coefficients.push(biquadCoefficients(band, sampleRate));
  }
  const ratio = MAX_FREQUENCY / MIN_FREQUENCY;
  for (let index = 0; index < points; index++) {
    const frequency = MIN_FREQUENCY * Math.pow(ratio, index / (points - 1));
    let gain = state.preamp || 0;
    for (const coefficient of coefficients) {
      gain += gainAt(coefficient, frequency, sampleRate);
    }
    result[index] = gain;
  }
  return result;
}
