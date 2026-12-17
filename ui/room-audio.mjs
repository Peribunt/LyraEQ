/*
 * Equalizer APO Studio room impulse response synthesis.
 * Pure ESM, deterministic, dependency-free: simulates the discrete channels
 * (2 speakers x image-source paths x 2 ears) with fractional-delay phase
 * manipulation, distance spreading, per-material frequency-dependent wall
 * absorption, head shadow / ILD, ear resonance, and a decorrelated diffuse
 * late tail shaped by per-band RT60. Also encodes stereo float WAV files and
 * generates deterministic mono test stimuli for UI preview.
 */

import {
  EAR_HEIGHT_M,
  SPEAKER_HEIGHT_M,
  absorptionAtFrequency,
  computeRoomMetrics,
  earResonanceCurve,
  normalizeRoomState,
  speedOfSound
} from './room-data.mjs';
import { earPositions, enumerateImageSources } from './room-acoustics.mjs';

const MIN_DURATION_SEC = 0.02;
const MAX_DURATION_SEC = 3;
const MIN_SAMPLE_RATE = 1000;
const MAX_SAMPLE_RATE = 192000;
const MAX_ORDER = 6;
const MAX_TIME_SEC = 3;
const PEAK_NORMALIZATION = 0.97;
const SINC_HALF = 5;
const ABSORPTION_HALF = 12;
const HEAD_HALF = 4;
const HEAD_LEVELS = 16;
const EAR_HALF = 32;
const EAR_BASE_MIX = 0.4;
const PINNA_HALF = 16;
const PINNA_LEVELS = 8;
const PINNA_CUE_FRONT_HZ = 4800;
const PINNA_CUE_REAR_HZ = 9500;
const SPEAKER_REFLECTION_DIRECTIVITY = 0.5;
const TAIL_ENERGY_RATIO = 0.25;
const TAIL_SEED_LEFT = 0x1a2b3c4d;
const TAIL_SEED_RIGHT = 0x5e6f7a8b;
const NOISE_SEED = 0x6c8e9cf5;

function clamp(value, min, max) {
  return Math.min(max, Math.max(min, value));
}

function finiteOr(value, fallback) {
  const number = Number(value);
  return Number.isFinite(number) ? number : fallback;
}

function clampInt(value, min, max, fallback) {
  const number = Number(value);
  if (!Number.isFinite(number)) return fallback;
  return clamp(Math.round(number), min, max);
}

function cleanZero(value) {
  return Object.is(value, -0) ? 0 : value;
}

function toMono(value) {
  return cleanZero(Number.isFinite(value) ? value : 0);
}

/* Deterministic 32-bit PRNG (mulberry32), never Math.random. */
function mulberry32(seed) {
  let state = seed >>> 0;
  return function next() {
    state = (state + 0x6d2b79f5) >>> 0;
    let t = state;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

function sinc(x) {
  if (Math.abs(x) < 1e-9) return 1;
  const px = Math.PI * x;
  return Math.sin(px) / px;
}

/*
 * Windowed-sinc fractional delay kernel. Offsets k = -SINC_HALF..SINC_HALF
 * sample a shifted impulse at delay = floor(delay) + frac relative to the
 * integer sample position. Normalised so DC gain stays 1 for every frac.
 */
function fractionalSincKernel(frac) {
  const size = SINC_HALF * 2 + 1;
  const kernel = new Float64Array(size);
  const radius = SINC_HALF + 1;
  let sum = 0;
  for (let index = 0; index < size; index += 1) {
    const k = index - SINC_HALF;
    const x = k - frac;
    const window = Math.abs(x) < radius
      ? 0.5 * (1 + Math.cos(Math.PI * x / radius))
      : 0;
    const value = sinc(x) * window;
    kernel[index] = value;
    sum += value;
  }
  if (Math.abs(sum) > 1e-12) {
    for (let index = 0; index < size; index += 1) kernel[index] /= sum;
  }
  return kernel;
}

function deltaKernel() {
  return { half: 0, data: new Float64Array([1]) };
}

function scaleKernel(kernel, scale) {
  if (scale === 1) return kernel;
  const data = new Float64Array(kernel.data.length);
  for (let index = 0; index < data.length; index += 1) {
    data[index] = kernel.data[index] * scale;
  }
  return { half: kernel.half, data };
}

/* Convolve two symmetric zero-phase kernels, keeping offsets centered at 0. */
function convolveKernels(a, b) {
  if (a.half === 0) return scaleKernel(b, a.data[0]);
  if (b.half === 0) return scaleKernel(a, b.data[0]);
  const half = a.half + b.half;
  const data = new Float64Array(half * 2 + 1);
  for (let ia = 0; ia < a.data.length; ia += 1) {
    const av = a.data[ia];
    if (av === 0) continue;
    for (let ib = 0; ib < b.data.length; ib += 1) {
      data[ia + ib] += av * b.data[ib];
    }
  }
  return { half, data };
}

/*
 * Design a symmetric (zero-phase) FIR kernel by inverse DFT of a real
 * magnitude response sampled on `bins` uniformly spaced frequency points.
 * The truncated kernel is Hann-windowed and rescaled so its DC gain matches
 * the requested response at 0 Hz.
 */
function designSymmetricKernel(responseFn, sampleRate, half, bins) {
  const M = bins;
  const halfBins = M / 2;
  const magnitudes = new Float64Array(halfBins + 1);
  for (let m = 0; m <= halfBins; m += 1) {
    const frequency = (m * sampleRate) / M;
    magnitudes[m] = finiteOr(responseFn(frequency), 1);
  }
  const data = new Float64Array(half * 2 + 1);
  const invM = 1 / M;
  for (let offset = 0; offset <= half; offset += 1) {
    let acc = magnitudes[0];
    for (let m = 1; m < halfBins; m += 1) {
      acc += 2 * magnitudes[m] * Math.cos((2 * Math.PI * m * offset) / M);
    }
    acc += magnitudes[halfBins] * (offset % 2 === 0 ? 1 : -1);
    let value = acc * invM;
    if (half > 0) {
      value *= 0.5 * (1 + Math.cos((Math.PI * offset) / half));
    }
    data[half + offset] = value;
    if (offset > 0) data[half - offset] = value;
  }
  let sum = 0;
  for (let index = 0; index < data.length; index += 1) sum += data[index];
  const targetDc = magnitudes[0];
  if (Math.abs(sum) > 1e-12 && Math.abs(targetDc) > 1e-12) {
    const scale = targetDc / sum;
    for (let index = 0; index < data.length; index += 1) data[index] *= scale;
  }
  return { half, data };
}

function interpolateLog(frequencies, values, frequency) {
  if (!Array.isArray(frequencies) || frequencies.length === 0) return 0;
  if (!Array.isArray(values) || values.length === 0) return 0;
  const count = Math.min(frequencies.length, values.length);
  if (count === 1) return finiteOr(values[0], 0);
  const f = Math.max(0, finiteOr(frequency, frequencies[0]));
  if (f <= frequencies[0]) return finiteOr(values[0], 0);
  if (f >= frequencies[count - 1]) return finiteOr(values[count - 1], 0);
  let lo = 0;
  let hi = count - 1;
  while (hi - lo > 1) {
    const mid = (lo + hi) >> 1;
    if (frequencies[mid] <= f) lo = mid;
    else hi = mid;
  }
  const fLo = frequencies[lo];
  const fHi = frequencies[hi];
  const span = Math.log(fHi / fLo);
  const t = Math.abs(span) > 1e-12 ? clamp(Math.log(f / fLo) / span, 0, 1) : 0;
  const vLo = finiteOr(values[lo], 0);
  const vHi = finiteOr(values[hi], 0);
  return vLo + (vHi - vLo) * t;
}

function scaledHalf(baseHalf, sampleRate) {
  return Math.max(baseHalf, Math.round((baseHalf * sampleRate) / 48000));
}

function designEarKernel(curve, sampleRate) {
  const frequencies = curve && curve.frequencies;
  const gains = curve && curve.gainDb;
  const responseFn = (frequency) => {
    // Base outer-ear resonance stays light; direction-dependent pinna cues
    // are applied per propagation path below.
    const gainDb = interpolateLog(frequencies, gains, frequency) * EAR_BASE_MIX;
    return Math.pow(10, clamp(gainDb, -60, 40) / 20);
  };
  return designSymmetricKernel(responseFn, sampleRate, scaledHalf(EAR_HALF, sampleRate), 512);
}

function designPinnaKernel(level, sampleRate, cache) {
  const key = clampInt(level, -PINNA_LEVELS, PINNA_LEVELS, 0);
  if (key === 0) return deltaKernel();
  const cached = cache.get(key);
  if (cached) return cached;
  const frontness = key / PINNA_LEVELS;
  const responseFn = (frequency) => {
    const f = Math.max(1, frequency);
    const frontCue = Math.exp(-0.5 * Math.pow(Math.log(f / PINNA_CUE_FRONT_HZ) / 0.28, 2)) * 2.2;
    const pinnaCue = Math.exp(-0.5 * Math.pow(Math.log(f / PINNA_CUE_REAR_HZ) / 0.24, 2)) * 1.8;
    const directionalDb = frontness * (frontCue + pinnaCue);
    return Math.pow(10, clamp(directionalDb, -6, 6) / 20);
  };
  const kernel = designSymmetricKernel(
    responseFn,
    sampleRate,
    scaledHalf(PINNA_HALF, sampleRate),
    256
  );
  cache.set(key, kernel);
  return kernel;
}

function designAbsorptionKernel(room, wallBounces, floorBounces, ceilingBounces, sampleRate, cache) {
  const key = `${wallBounces}|${floorBounces}|${ceilingBounces}`;
  const cached = cache.get(key);
  if (cached) return cached;
  if (wallBounces + floorBounces + ceilingBounces === 0) {
    const kernel = deltaKernel();
    cache.set(key, kernel);
    return kernel;
  }
  const responseFn = (frequency) => {
    const f = Math.max(1, frequency);
    const wallR = Math.sqrt(clamp(1 - absorptionAtFrequency(room.wallMaterial, f), 0.0001, 1));
    const floorR = Math.sqrt(clamp(1 - absorptionAtFrequency(room.floorMaterial, f), 0.0001, 1));
    const ceilingR = Math.sqrt(clamp(1 - absorptionAtFrequency(room.ceilingMaterial, f), 0.0001, 1));
    return (
      Math.pow(wallR, wallBounces) *
      Math.pow(floorR, floorBounces) *
      Math.pow(ceilingR, ceilingBounces)
    );
  };
  const kernel = designSymmetricKernel(responseFn, sampleRate, scaledHalf(ABSORPTION_HALF, sampleRate), 128);
  cache.set(key, kernel);
  return kernel;
}

function designHeadKernel(level, sampleRate, cache) {
  const key = clampInt(level, 0, HEAD_LEVELS, 0);
  if (key === 0) return deltaKernel();
  const cached = cache.get(key);
  if (cached) return cached;
  const strength = key / HEAD_LEVELS;
  const responseFn = (frequency) => {
    const f = Math.max(0, frequency);
    const hf = (f * f) / (f * f + 2500 * 2500);
    const attenuationDb = strength * (2 + 14 * hf);
    return Math.pow(10, -attenuationDb / 20);
  };
  const kernel = designSymmetricKernel(responseFn, sampleRate, scaledHalf(HEAD_HALF, sampleRate), 64);
  cache.set(key, kernel);
  return kernel;
}

function countBounces(path) {
  const hits = path && path.hits;
  if (hits && typeof hits === 'object') {
    const wall = Number.isFinite(hits.wall)
      ? hits.wall
      : (finiteOr(hits.x, 0) + finiteOr(hits.y, 0));
    const floor = Number.isFinite(hits.floor) ? hits.floor : 0;
    const ceiling = Number.isFinite(hits.ceiling) ? hits.ceiling : 0;
    return {
      wall: Math.max(0, Math.round(finiteOr(wall, 0))),
      floor: Math.max(0, Math.round(finiteOr(floor, 0))),
      ceiling: Math.max(0, Math.round(finiteOr(ceiling, 0)))
    };
  }
  const bounces = (path && path.bounces) || {};
  const bx = Math.max(0, Math.round(finiteOr(bounces.x, 0)));
  const by = Math.max(0, Math.round(finiteOr(bounces.y, 0)));
  const bz = Math.max(0, Math.round(finiteOr(bounces.z, 0)));
  return {
    wall: bx + by,
    floor: Math.ceil(bz / 2),
    ceiling: Math.floor(bz / 2)
  };
}

function addPathToChannel(target, lengthSamples, n0, baseGain, kernel, sincKernel) {
  const sHalf = SINC_HALF;
  const kh = kernel.half;
  const kData = kernel.data;
  const kLen = kData.length;
  for (let ki = -sHalf; ki <= sHalf; ki += 1) {
    const sv = sincKernel[ki + sHalf];
    if (sv === 0) continue;
    const weighted = baseGain * sv;
    const base = n0 + ki - kh;
    let jStart = 0;
    let jEnd = kLen;
    if (base < 0) jStart = -base;
    if (base + jEnd > lengthSamples) jEnd = lengthSamples - base;
    for (let j = jStart; j < jEnd; j += 1) {
      target[base + j] += weighted * kData[j];
    }
  }
}

function makeTailEar(tailLen, sampleRate, bands, seed) {
  const out = new Float64Array(tailLen);
  if (tailLen <= 0) return out;
  if (!Array.isArray(bands) || bands.length === 0) return out;

  let maxRt = 1e-9;
  for (const band of bands) {
    maxRt = Math.max(maxRt, clamp(finiteOr(band.rt60Sabine, 0.1), 0.02, 30));
  }

  const states = [];
  for (const band of bands) {
    const frequencyHz = finiteOr(band.frequencyHz, 1000);
    const freq = clamp(frequencyHz, 20, sampleRate * 0.45);
    const w0 = (2 * Math.PI * freq) / sampleRate;
    const q = 1.4;
    const alpha = Math.sin(w0) / (2 * q);
    const a0 = 1 + alpha;
    const rt = clamp(finiteOr(band.rt60Sabine, 0.1), 0.02, 30);
    const reflection = clamp(finiteOr(band.reflectionCoefficient, 0.5), 0.05, 1);
    const weight = (
      reflection *
      Math.sqrt(rt / maxRt) /
      Math.sqrt(Math.max(freq, 100) / 1000)
    );
    states.push({
      b0: alpha / a0,
      b2: -alpha / a0,
      a1: (-2 * Math.cos(w0)) / a0,
      a2: (1 - alpha) / a0,
      x1: 0,
      x2: 0,
      y1: 0,
      y2: 0,
      env: 1,
      decay: Math.exp(-6.9078 / (rt * sampleRate)),
      weight
    });
  }

  const rng = mulberry32(seed);
  const fadeSamples = Math.min(
    Math.round(sampleRate * 0.01),
    Math.max(1, Math.floor(tailLen / 4))
  );
  for (let n = 0; n < tailLen; n += 1) {
    const white = rng() * 2 - 1;
    let sum = 0;
    for (let si = 0; si < states.length; si += 1) {
      const st = states[si];
      const y = st.b0 * white + st.b2 * st.x2 - st.a1 * st.y1 - st.a2 * st.y2;
      sum += y * st.env * st.weight;
      st.env *= st.decay;
      st.x2 = st.x1;
      st.x1 = white;
      st.y2 = st.y1;
      st.y1 = y;
    }
    out[n] = sum;
  }
  if (fadeSamples > 0) {
    for (let n = 0; n < fadeSamples; n += 1) {
      out[n] *= n / fadeSamples;
    }
    for (let n = 0; n < fadeSamples; n += 1) {
      out[tailLen - 1 - n] *= n / fadeSamples;
    }
  }
  return out;
}

/* Zero-phase convolution of a dense signal with a centered kernel. */
function applyZeroPhaseKernel(input, kernel) {
  const length = input.length;
  const output = new Float64Array(length);
  const half = kernel.half;
  const data = kernel.data;
  if (half === 0) {
    const scalar = data[0];
    for (let n = 0; n < length; n += 1) output[n] = input[n] * scalar;
    return output;
  }
  for (let n = 0; n < length; n += 1) {
    const oLo = Math.max(-half, n - (length - 1));
    const oHi = Math.min(half, n);
    let acc = 0;
    for (let o = oLo; o <= oHi; o += 1) {
      acc += data[half + o] * input[n - o];
    }
    output[n] = acc;
  }
  return output;
}

function pickDefaultDuration(maxTimeSec, metrics, includeLateTail) {
  const bands = metrics && Array.isArray(metrics.bands) ? metrics.bands : [];
  let maxRt60 = 0.3;
  for (const band of bands) {
    maxRt60 = Math.max(maxRt60, clamp(finiteOr(band.rt60Sabine, 0.3), 0.05, 20));
  }
  if (includeLateTail) {
    return clamp(Math.max(maxTimeSec + 0.1, maxRt60 * 1.05), 0.25, MAX_DURATION_SEC);
  }
  return clamp(maxTimeSec + 0.05, 0.1, MAX_DURATION_SEC);
}

/**
 * Synthesize a stereo binaural room impulse response by simulating the
 * discrete speaker x image-source path x ear channels plus a deterministic
 * diffuse late tail. Returns peak-normalised finite Float32Array channels.
 */
export function synthesizeRoomResponse(roomInput, options = {}) {
  const room = normalizeRoomState(roomInput);
  const opts = options && typeof options === 'object' ? options : {};
  const metrics = computeRoomMetrics(room);
  const soundSpeed = speedOfSound(room.temperatureC);

  const sampleRate = clampInt(opts.sampleRate, MIN_SAMPLE_RATE, MAX_SAMPLE_RATE, 48000);
  const reflectionOrder = clampInt(
    opts.maxOrder === undefined ? room.reflectionOrder : opts.maxOrder,
    0,
    MAX_ORDER,
    room.reflectionOrder
  );
  const optionTime = Number(opts.maxTimeSec);
  const maxTimeSec = clamp(
    Number.isFinite(optionTime) && optionTime > 0
      ? optionTime
      : room.maxReflectionTimeMs / 1000,
    0.001,
    MAX_TIME_SEC
  );
  const includeLateTail = opts.includeLateTail !== false;
  const onlySpeaker = opts.onlySpeaker === undefined || opts.onlySpeaker === null
    ? null
    : clampInt(opts.onlySpeaker, 0, Math.max(0, room.speakers.length - 1), 0);
  const tailSeedSalt = clampInt(opts.tailSeedSalt, 0, 0x7fffffff, 0) >>> 0;
  const normalizeOutput = opts.normalize !== false;

  const optionDuration = Number(opts.durationSec);
  const defaultDuration = pickDefaultDuration(maxTimeSec, metrics, includeLateTail);
  const durationSec = clamp(
    Number.isFinite(optionDuration) && optionDuration > 0 ? optionDuration : defaultDuration,
    MIN_DURATION_SEC,
    MAX_DURATION_SEC
  );
  const lengthSamples = Math.max(1, Math.round(durationSec * sampleRate));
  const effectiveDurationSec = lengthSamples / sampleRate;

  const earlyLeft = new Float64Array(lengthSamples);
  const earlyRight = new Float64Array(lengthSamples);

  const curve = earResonanceCurve(96, room.temperatureC);
  const ears = earPositions(room);
  const listenerCenter = {
    x: room.listener.x,
    y: room.listener.y,
    z: EAR_HEIGHT_M
  };
  const facingRad = ears && Number.isFinite(ears.facingRad)
    ? ears.facingRad
    : (room.listener.facingDeg * Math.PI) / 180;
  const rightVec = ears && ears.rightVec
    ? ears.rightVec
    : { x: Math.cos(facingRad), y: Math.sin(facingRad) };
  const frontVec = { x: Math.sin(facingRad), y: -Math.cos(facingRad) };

  const earDefs = [
    { name: 'left', sign: -1, position: ears.left, target: earlyLeft },
    { name: 'right', sign: 1, position: ears.right, target: earlyRight }
  ];

  const caches = {
    absorption: new Map(),
    head: new Map(),
    pinna: new Map(),
    combined: new Map()
  };
  const countByEar = { left: 0, right: 0 };
  const enumerateOptions = { maxOrder: reflectionOrder, maxTimeSec, soundSpeed };
  const speakerGains = new Array(room.speakers.length);

  for (let speakerIndex = 0; speakerIndex < room.speakers.length; speakerIndex += 1) {
    const speaker = room.speakers[speakerIndex];
    const gainDb = clamp(finiteOr(speaker.gainDb, 0), -24, 24);
    const polarity = speaker.polarity === -1 ? -1 : 1;
    speakerGains[speakerIndex] = Math.pow(10, gainDb / 20) * polarity;
  }

  for (let speakerIndex = 0; speakerIndex < room.speakers.length; speakerIndex += 1) {
    if (onlySpeaker !== null && speakerIndex !== onlySpeaker) continue;
    const speaker = room.speakers[speakerIndex];
    const speakerGain = speakerGains[speakerIndex];
    if (!Number.isFinite(speakerGain) || speakerGain === 0) continue;
    const source = {
      x: speaker.x,
      y: speaker.y,
      z: SPEAKER_HEIGHT_M
    };

    for (const earDef of earDefs) {
      const paths = enumerateImageSources(room, source, earDef.position, enumerateOptions);
      for (const path of paths) {
        const imageX = finiteOr(path.x, source.x);
        const imageY = finiteOr(path.y, source.y);
        let distanceM = Number.isFinite(path.distanceM) && path.distanceM > 0
          ? path.distanceM
          : Math.hypot(
            earDef.position.x - imageX,
            earDef.position.y - imageY,
            earDef.position.z - finiteOr(path.z, source.z)
          );
        if (!Number.isFinite(distanceM) || distanceM <= 0) distanceM = 0.05;

        const delayMs = Number.isFinite(path.delayMs)
          ? path.delayMs
          : (distanceM / soundSpeed) * 1000;
        if (!Number.isFinite(delayMs) || delayMs < 0) continue;
        if (path.order > 0 && delayMs / 1000 > maxTimeSec + 1e-9) continue;
        const delaySamples = (delayMs / 1000) * sampleRate;
        if (!Number.isFinite(delaySamples) || delaySamples >= lengthSamples) continue;

        countByEar[earDef.name] += 1;

        const dx = imageX - listenerCenter.x;
        const dy = imageY - listenerCenter.y;
        const horizontal = Math.hypot(dx, dy);
        const lateral = horizontal > 1e-9
          ? (dx * rightVec.x + dy * rightVec.y) / horizontal
          : 0;
        const sameSide = earDef.sign * lateral;
        const shadowStrength = clamp(-sameSide, 0, 1);
        const shadowLevel = Math.round(shadowStrength * HEAD_LEVELS);
        const frontness = horizontal > 1e-9
          ? clamp((dx * frontVec.x + dy * frontVec.y) / horizontal, -1, 1)
          : 0;
        const pinnaLevel = Math.round(frontness * PINNA_LEVELS);

        const bounces = countBounces(path);
        const combinedKey = `${bounces.wall}|${bounces.floor}|${bounces.ceiling}|${shadowLevel}|${pinnaLevel}`;
        let kernel = caches.combined.get(combinedKey);
        if (!kernel) {
          const absorptionKernel = designAbsorptionKernel(
            room,
            bounces.wall,
            bounces.floor,
            bounces.ceiling,
            sampleRate,
            caches.absorption
          );
          const headKernel = designHeadKernel(shadowLevel, sampleRate, caches.head);
          const pinnaKernel = designPinnaKernel(pinnaLevel, sampleRate, caches.pinna);
          kernel = convolveKernels(convolveKernels(absorptionKernel, headKernel), pinnaKernel);
          caches.combined.set(combinedKey, kernel);
        }

        const order = Math.max(0, Math.round(finiteOr(path.order, 0)));
        const directivity = Math.pow(SPEAKER_REFLECTION_DIRECTIVITY, order);
        const baseGain = (speakerGain * directivity) / Math.max(distanceM, 0.05);
        const n0 = Math.floor(delaySamples);
        const frac = delaySamples - n0;
        const sincKernel = fractionalSincKernel(frac);
        addPathToChannel(
          earDef.target,
          lengthSamples,
          n0,
          baseGain,
          kernel,
          sincKernel
        );
      }
    }
  }

  const virtualChannels = countByEar.left + countByEar.right;
  const earlyPathCount = Math.round((countByEar.left + countByEar.right) / 2);

  if (includeLateTail) {
    const maxTailStartSec = Math.min(maxTimeSec * 0.1, 0.01);
    const tailStartSample = Math.max(
      0,
      Math.min(lengthSamples, Math.floor(maxTailStartSec * sampleRate))
    );
    const tailLen = lengthSamples - tailStartSample;
    if (tailLen > 0) {
      let earlyEnergy = 0;
      for (let n = 0; n < lengthSamples; n += 1) {
        const lv = earlyLeft[n];
        const rv = earlyRight[n];
        if (Number.isFinite(lv)) earlyEnergy += lv * lv;
        if (Number.isFinite(rv)) earlyEnergy += rv * rv;
      }
      const bands = Array.isArray(metrics.bands) ? metrics.bands : [];
      const tailLeft = makeTailEar(tailLen, sampleRate, bands, (TAIL_SEED_LEFT + tailSeedSalt) >>> 0);
      const tailRight = makeTailEar(tailLen, sampleRate, bands, (TAIL_SEED_RIGHT + tailSeedSalt) >>> 0);
      let tailEnergy = 0;
      let tailPeak = 0;
      for (let n = 0; n < tailLen; n += 1) {
        const lv = tailLeft[n];
        const rv = tailRight[n];
        if (Number.isFinite(lv)) {
          tailEnergy += lv * lv;
          if (Math.abs(lv) > tailPeak) tailPeak = Math.abs(lv);
        }
        if (Number.isFinite(rv)) {
          tailEnergy += rv * rv;
          if (Math.abs(rv) > tailPeak) tailPeak = Math.abs(rv);
        }
      }
      let scale = 0;
      if (tailEnergy > 0 && Number.isFinite(tailEnergy)) {
        scale = earlyEnergy > 0 && Number.isFinite(earlyEnergy)
          ? Math.sqrt((TAIL_ENERGY_RATIO * earlyEnergy) / tailEnergy)
          : (tailPeak > 0 ? 0.05 / tailPeak : 0);
      }
      if (scale > 0) {
        for (let n = 0; n < tailLen; n += 1) {
          earlyLeft[tailStartSample + n] += tailLeft[n] * scale;
          earlyRight[tailStartSample + n] += tailRight[n] * scale;
        }
      }
    }
  }

  const earKernel = designEarKernel(curve, sampleRate);
  const shapedLeft = applyZeroPhaseKernel(earlyLeft, earKernel);
  const shapedRight = applyZeroPhaseKernel(earlyRight, earKernel);

  let maxAbs = 0;
  for (let n = 0; n < lengthSamples; n += 1) {
    const al = Math.abs(shapedLeft[n]);
    const ar = Math.abs(shapedRight[n]);
    if (Number.isFinite(al) && al > maxAbs) maxAbs = al;
    if (Number.isFinite(ar) && ar > maxAbs) maxAbs = ar;
  }
  const normalizeGain = maxAbs > 0 && Number.isFinite(maxAbs)
    ? (normalizeOutput ? PEAK_NORMALIZATION / maxAbs : 1)
    : 0;

  const left = new Float32Array(lengthSamples);
  const right = new Float32Array(lengthSamples);
  let peakLeft = 0;
  let peakRight = 0;
  let peakTimeMsLeft = 0;
  let peakTimeMsRight = 0;
  for (let n = 0; n < lengthSamples; n += 1) {
    const lv = toMono(shapedLeft[n] * normalizeGain);
    const rv = toMono(shapedRight[n] * normalizeGain);
    left[n] = lv;
    right[n] = rv;
    const al = Math.abs(left[n]);
    const ar = Math.abs(right[n]);
    if (al > peakLeft) {
      peakLeft = al;
      peakTimeMsLeft = (n / sampleRate) * 1000;
    }
    if (ar > peakRight) {
      peakRight = ar;
      peakTimeMsRight = (n / sampleRate) * 1000;
    }
  }

  return {
    sampleRate,
    lengthSamples,
    durationSec: effectiveDurationSec,
    left,
    right,
    peakAbs: Math.max(peakLeft, peakRight),
    peakTimeMsLeft: peakLeft > 0 ? peakTimeMsLeft : 0,
    peakTimeMsRight: peakRight > 0 ? peakTimeMsRight : 0,
    virtualChannels,
    earlyPathCount,
    reflectionOrder,
    maxTimeSec,
    metrics,
    earCurve: curve
  };
}

function nextPowerOfTwo(value) {
  let result = 1;
  while (result < value) result <<= 1;
  return result;
}

function frequencyMagnitudeSpectrum(samples) {
  const size = nextPowerOfTwo(Math.max(1, samples ? samples.length : 0));
  const real = new Float64Array(size);
  const imag = new Float64Array(size);
  if (samples) {
    for (let n = 0; n < samples.length; n += 1) {
      const value = Number(samples[n]);
      real[n] = Number.isFinite(value) ? value : 0;
    }
  }
  for (let i = 1, j = 0; i < size; i += 1) {
    let bit = size >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) {
      const temp = real[i];
      real[i] = real[j];
      real[j] = temp;
    }
  }
  for (let length = 2; length <= size; length <<= 1) {
    const half = length >> 1;
    const angle = (-2 * Math.PI) / length;
    const stepReal = Math.cos(angle);
    const stepImag = Math.sin(angle);
    for (let start = 0; start < size; start += length) {
      let curReal = 1;
      let curImag = 0;
      for (let j = 0; j < half; j += 1) {
        const uReal = real[start + j];
        const uImag = imag[start + j];
        const vReal = real[start + j + half] * curReal - imag[start + j + half] * curImag;
        const vImag = real[start + j + half] * curImag + imag[start + j + half] * curReal;
        real[start + j] = uReal + vReal;
        imag[start + j] = uImag + vImag;
        real[start + j + half] = uReal - vReal;
        imag[start + j + half] = uImag - vImag;
        const nextReal = curReal * stepReal - curImag * stepImag;
        curImag = curReal * stepImag + curImag * stepReal;
        curReal = nextReal;
      }
    }
  }
  const half = (size >> 1) + 1;
  const magnitudes = new Float64Array(half);
  for (let bin = 0; bin < half; bin += 1) {
    magnitudes[bin] = Math.hypot(real[bin], imag[bin]);
  }
  return { magnitudes, size };
}

/**
 * Synthesize one stereo (left/right ear) response per virtual speaker so a
 * stereo input can drive speaker A from L and speaker B from R through four
 * independent room channels. Responses are scaled jointly (not per speaker)
 * to preserve relative speaker gain and polarity.
 *
 * options.normalization: 'peak' (default, 0.97 sample peak), 'energy' (unit
 * maximum channel energy), 'response' (0.95 maximum transfer magnitude so
 * room-gain peaks cannot clip), or 'none'.
 */
export function synthesizeRoomSpeakerResponses(roomInput, options = {}) {
  const room = normalizeRoomState(roomInput);
  const opts = options && typeof options === 'object' ? options : {};
  const mode = opts.normalization === 'energy'
    ? 'energy'
    : (opts.normalization === 'response'
      ? 'response'
      : (opts.normalization === 'none' ? 'none' : 'peak'));

  const rawSpeakers = [];
  for (let index = 0; index < room.speakers.length; index += 1) {
    rawSpeakers.push(synthesizeRoomResponse(room, {
      ...opts,
      onlySpeaker: index,
      normalize: false,
      tailSeedSalt: (((index + 1) * 0x13579bdf) & 0x7fffffff) >>> 0
    }));
  }

  let maxPeak = 0;
  let maxEnergy = 0;
  let maxResponse = 0;
  for (const res of rawSpeakers) {
    for (const channel of [res.left, res.right]) {
      let energy = 0;
      for (let n = 0; n < channel.length; n += 1) {
        const value = Number(channel[n]);
        if (!Number.isFinite(value)) continue;
        const magnitude = Math.abs(value);
        if (magnitude > maxPeak) maxPeak = magnitude;
        energy += value * value;
      }
      if (energy > maxEnergy) maxEnergy = energy;
    }
  }
  if (mode === 'response' && rawSpeakers.length > 0) {
    // Both speakers can contribute in phase to each ear, so bound the
    // worst-case stereo ear output (sum of speaker magnitudes per bin).
    const sampleRate = rawSpeakers[0].sampleRate;
    const spectra = rawSpeakers.map((res) => ({
      left: frequencyMagnitudeSpectrum(res.left),
      right: frequencyMagnitudeSpectrum(res.right)
    }));
    const size = spectra[0].left.size;
    const minBin = Math.max(1, Math.ceil((20 * size) / sampleRate));
    const maxBin = Math.min(
      size >> 1,
      Math.floor((Math.min(20000, sampleRate * 0.45) * size) / sampleRate)
    );
    for (const ear of ['left', 'right']) {
      const bins = spectra[0][ear].magnitudes.length;
      for (let bin = minBin; bin <= maxBin && bin < bins; bin += 1) {
        let combined = 0;
        for (const spectrum of spectra) combined += spectrum[ear].magnitudes[bin];
        if (combined > maxResponse) maxResponse = combined;
      }
    }
  }

  let scale = 0;
  if (maxPeak > 0 && Number.isFinite(maxPeak)) {
    if (mode === 'energy') {
      scale = maxEnergy > 0 && Number.isFinite(maxEnergy) ? 1 / Math.sqrt(maxEnergy) : 0;
    } else if (mode === 'response') {
      scale = maxResponse > 0 && Number.isFinite(maxResponse) ? 0.95 / maxResponse : 0;
    } else if (mode === 'peak') {
      scale = PEAK_NORMALIZATION / maxPeak;
    } else {
      scale = 1;
    }
  }

  const speakers = rawSpeakers.map((res) => {
    const left = new Float32Array(res.lengthSamples);
    const right = new Float32Array(res.lengthSamples);
    let peakAbs = 0;
    let energy = 0;
    for (let n = 0; n < res.lengthSamples; n += 1) {
      const lv = toMono(res.left[n] * scale);
      const rv = toMono(res.right[n] * scale);
      left[n] = lv;
      right[n] = rv;
      const al = Math.abs(lv);
      const ar = Math.abs(rv);
      if (al > peakAbs) peakAbs = al;
      if (ar > peakAbs) peakAbs = ar;
      energy += lv * lv + rv * rv;
    }
    return { left, right, peakAbs, energy };
  });

  const first = rawSpeakers[0];
  return {
    sampleRate: first.sampleRate,
    lengthSamples: first.lengthSamples,
    durationSec: first.durationSec,
    speakers,
    peakAbs: Math.max(0, ...speakers.map((speaker) => speaker.peakAbs)),
    normalization: mode,
    virtualChannels: rawSpeakers.reduce((sum, res) => sum + res.virtualChannels, 0),
    earlyPathCount: rawSpeakers.reduce((sum, res) => sum + res.earlyPathCount, 0),
    reflectionOrder: first.reflectionOrder,
    maxTimeSec: first.maxTimeSec,
    metrics: first.metrics,
    earCurve: first.earCurve
  };
}

function writeAscii(view, offset, text) {
  for (let index = 0; index < text.length; index += 1) {
    view.setUint8(offset + index, text.charCodeAt(index));
  }
}

/**
 * Encode one or more Float32 channels as a 32-bit IEEE float WAV (format tag 3).
 * Channels are interleaved in array order.
 */
export function encodeFloat32Wav(channels, sampleRate) {
  const list = Array.isArray(channels)
    ? channels.filter((channel) => channel && typeof channel.length === 'number')
    : [];
  const channelCount = Math.max(1, list.length);
  let frames = list.length > 0 ? list[0].length : 0;
  for (let index = 1; index < list.length; index += 1) {
    frames = Math.min(frames, list[index].length);
  }
  frames = Math.max(0, frames);
  const rate = clampInt(sampleRate, 1, 0x7fffffff, 48000);
  const blockAlign = channelCount * 4;
  const dataBytes = frames * blockAlign;
  const bytes = new Uint8Array(44 + dataBytes);
  const view = new DataView(bytes.buffer);

  writeAscii(view, 0, 'RIFF');
  view.setUint32(4, 36 + dataBytes, true);
  writeAscii(view, 8, 'WAVE');
  writeAscii(view, 12, 'fmt ');
  view.setUint32(16, 16, true);
  view.setUint16(20, 3, true);
  view.setUint16(22, channelCount, true);
  view.setUint32(24, rate, true);
  view.setUint32(28, rate * blockAlign, true);
  view.setUint16(32, blockAlign, true);
  view.setUint16(34, 32, true);
  writeAscii(view, 36, 'data');
  view.setUint32(40, dataBytes, true);

  let offset = 44;
  for (let frame = 0; frame < frames; frame += 1) {
    for (let channel = 0; channel < channelCount; channel += 1) {
      const value = list.length > channel ? Number(list[channel][frame]) : 0;
      view.setFloat32(offset, Number.isFinite(value) ? value : 0, true);
      offset += 4;
    }
  }
  return bytes;
}

/**
 * Encode stereo Float32 channels as a 32-bit IEEE float WAV (format tag 3).
 */
export function encodeStereoFloat32Wav(left, right, sampleRate) {
  return encodeFloat32Wav([left, right], sampleRate);
}

function normalizeMonoPeak(values, targetPeak) {
  const out = new Float32Array(values.length);
  let peak = 0;
  for (let index = 0; index < values.length; index += 1) {
    const abs = Math.abs(values[index]);
    if (Number.isFinite(abs) && abs > peak) peak = abs;
  }
  if (peak <= 0 || !Number.isFinite(peak)) {
    for (let index = 0; index < out.length; index += 1) {
      out[index] = toMono(values[index]);
    }
    return out;
  }
  const scale = targetPeak / peak;
  for (let index = 0; index < out.length; index += 1) {
    out[index] = toMono(values[index] * scale);
  }
  return out;
}

function renderClick(sampleRate) {
  const cutoffHz = Math.min(8000, sampleRate * 0.4);
  const normalizedCutoff = cutoffHz / sampleRate;
  const half = Math.max(8, Math.ceil((3 * sampleRate) / cutoffHz));
  const length = half * 2 + 1;
  const values = new Float64Array(length);
  for (let n = 0; n < length; n += 1) {
    const x = n - half;
    const window = 0.5 * (1 + Math.cos((Math.PI * x) / half));
    values[n] = 2 * normalizedCutoff * sinc(2 * normalizedCutoff * x) * window;
  }
  return normalizeMonoPeak(values, 0.9);
}

function renderNoise(sampleRate) {
  const length = Math.max(256, Math.round(sampleRate * 0.5));
  const values = new Float64Array(length);
  const rng = mulberry32(NOISE_SEED);
  const fade = Math.max(1, Math.min(Math.round(sampleRate * 0.01), Math.floor(length / 2)));
  let b0 = 0;
  let b1 = 0;
  let b2 = 0;
  let b3 = 0;
  let b4 = 0;
  let b5 = 0;
  let b6 = 0;
  for (let n = 0; n < length; n += 1) {
    const white = rng() * 2 - 1;
    b0 = 0.99886 * b0 + white * 0.0555179;
    b1 = 0.99332 * b1 + white * 0.0750759;
    b2 = 0.969 * b2 + white * 0.153852;
    b3 = 0.8665 * b3 + white * 0.3104856;
    b4 = 0.55 * b4 + white * 0.5329522;
    b5 = -0.7616 * b5 - white * 0.016898;
    const pink = b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362;
    b6 = white * 0.115926;
    let envelope = 1;
    if (n < fade) envelope = n / fade;
    else if (n >= length - fade) envelope = (length - 1 - n) / fade;
    values[n] = pink * envelope;
  }
  return normalizeMonoPeak(values, 0.9);
}

function renderSweep(sampleRate) {
  const length = Math.max(64, Math.round(sampleRate));
  const values = new Float64Array(length);
  const f0 = 20;
  const f1 = Math.max(f0 * 1.1, Math.min(20000, sampleRate * 0.45));
  const ratio = f1 / f0;
  const duration = (length - 1) / sampleRate;
  const phaseScale = (2 * Math.PI * f0 * duration) / Math.log(ratio);
  const step = Math.pow(ratio, 1 / Math.max(1, length - 1));
  const fade = Math.max(1, Math.min(Math.round(sampleRate * 0.005), Math.floor(length / 4)));
  let powered = 1;
  for (let n = 0; n < length; n += 1) {
    let envelope = 1;
    if (n < fade) envelope = n / fade;
    else if (n >= length - fade) envelope = (length - 1 - n) / fade;
    values[n] = 0.85 * envelope * Math.sin(phaseScale * (powered - 1));
    powered *= step;
  }
  return normalizeMonoPeak(values, 0.9);
}

/**
 * Deterministic mono test stimulus for room preview.
 * kind: 'click' (short band-limited click), 'noise' (pink-ish 0.5 s burst),
 * or 'sweep' (log sweep 20 Hz .. 20 kHz, ~1 s).
 */
export function renderTestStimulus(kind = 'click', sampleRate = 48000) {
  const normalizedKind = String(kind === undefined || kind === null ? 'click' : kind)
    .trim()
    .toLowerCase();
  const rate = clampInt(sampleRate, MIN_SAMPLE_RATE, MAX_SAMPLE_RATE, 48000);
  if (normalizedKind === 'noise') return renderNoise(rate);
  if (normalizedKind === 'sweep') return renderSweep(rate);
  return renderClick(rate);
}
