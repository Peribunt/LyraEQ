import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';

import {
  BAND_CENTERS_HZ,
  DEFAULT_ROOM_STATE,
  EAR_CANAL_LENGTH_M,
  EAR_HEIGHT_M,
  EAR_TO_EAR_M,
  HEAD_RADIUS_M,
  HEAD_WIDTH_M,
  MATERIALS,
  SPEAKER_HEIGHT_M,
  SPEED_OF_SOUND_DRY_20C,
  absorptionAtFrequency,
  computeRoomMetrics,
  defaultRoomPositions,
  earResonanceCurve,
  normalizeRoomState,
  speedOfSound
} from '../room-data.mjs';
import {
  computeReflectionSummary,
  earPositions,
  enumerateImageSources
} from '../room-acoustics.mjs';
import {
  encodeFloat32Wav,
  encodeStereoFloat32Wav,
  renderTestStimulus,
  synthesizeRoomResponse,
  synthesizeRoomSpeakerResponses
} from '../room-audio.mjs';
import { generateRoomApoConfig, generateRoomBrirApoConfig } from '../room-config.mjs';
import { createTopDownLayout, hitTestTopDown } from '../room-topdown.mjs';
import {
  DEFAULT_VIEW3D_STATE,
  buildRoomView3DScene,
  getDimensionDragVector3D,
  hitTestRoom3D,
  normalizeView3DState
} from '../room-view3d.mjs';
import { startServer } from '../server.js';

function assertAllFinite(samples, label = 'samples') {
  assert.ok(samples && typeof samples.length === 'number', `${label} must be array-like`);
  for (let index = 0; index < samples.length; index += 1) {
    assert.ok(Number.isFinite(samples[index]), `${label}[${index}] is not finite`);
  }
}

function peakOf(samples) {
  let peak = 0;
  for (let index = 0; index < samples.length; index += 1) {
    const value = Math.abs(samples[index]);
    if (Number.isFinite(value) && value > peak) peak = value;
  }
  return peak;
}

function assertSamplesEqual(a, b, label = 'samples') {
  assert.equal(a.length, b.length, `${label} length differs`);
  for (let index = 0; index < a.length; index += 1) {
    assert.equal(a[index], b[index], `${label} differs at index ${index}`);
  }
}

function assertCanonicalRoom(room) {
  assert.equal(room.version, 1);
  for (const key of ['width', 'depth', 'height', 'temperatureC', 'reflectionOrder', 'maxReflectionTimeMs']) {
    assert.ok(Number.isFinite(room[key]), `${key} must be finite`);
  }
  assert.ok(room.width >= 1.5 && room.width <= 20, 'width out of range');
  assert.ok(room.depth >= 1.5 && room.depth <= 20, 'depth out of range');
  assert.ok(room.height >= 1.5 && room.height <= 6, 'height out of range');
  assert.ok(room.temperatureC >= 0 && room.temperatureC <= 40, 'temperature out of range');
  assert.ok(Number.isInteger(room.reflectionOrder) && room.reflectionOrder >= 0 && room.reflectionOrder <= 6);
  assert.ok(room.maxReflectionTimeMs >= 20 && room.maxReflectionTimeMs <= 1000);
  assert.ok(MATERIALS[room.wallMaterial], 'wall material must be valid');
  assert.ok(MATERIALS[room.floorMaterial], 'floor material must be valid');
  assert.ok(MATERIALS[room.ceilingMaterial], 'ceiling material must be valid');
  assert.ok(room.listener && typeof room.listener === 'object');
  assert.ok(Number.isFinite(room.listener.x) && room.listener.x >= 0 && room.listener.x <= room.width);
  assert.ok(Number.isFinite(room.listener.y) && room.listener.y >= 0 && room.listener.y <= room.depth);
  assert.ok(Number.isFinite(room.listener.facingDeg) && room.listener.facingDeg >= 0 && room.listener.facingDeg < 360);
  assert.ok(Array.isArray(room.speakers) && room.speakers.length === 2, 'always exactly 2 speakers');
  for (const speaker of room.speakers) {
    assert.ok(Number.isFinite(speaker.x) && speaker.x >= 0 && speaker.x <= room.width);
    assert.ok(Number.isFinite(speaker.y) && speaker.y >= 0 && speaker.y <= room.depth);
    assert.ok(Number.isFinite(speaker.gainDb));
    assert.ok(speaker.polarity === 1 || speaker.polarity === -1);
  }
}

function channelEnergy(samples) {
  let total = 0;
  for (let index = 0; index < samples.length; index += 1) {
    total += samples[index] * samples[index];
  }
  return total;
}

function asciiAt(bytes, offset, length) {
  let text = '';
  for (let index = 0; index < length; index += 1) {
    text += String.fromCharCode(bytes[offset + index]);
  }
  return text;
}

const CHANNEL_NAME = /^[A-Za-z][A-Za-z0-9_]*$/;

/*
 * Parse the generated Equalizer APO snippet line by line, validating command
 * syntax, channel references, delay application, and stereo mixing.
 */
function validateRoomApoConfig(config) {
  assert.equal(typeof config, 'string');
  assert.ok(config.length > 0);
  assert.ok(!/\b(?:NaN|Infinity|undefined|null)\b/.test(config), 'config contains non-finite or undefined text');

  const hasCrlf = config.includes('\r\n');
  if (hasCrlf) {
    assert.ok(!/(^|[^\r])\n/.test(config), 'line endings must be consistently CRLF');
  } else {
    assert.ok(!config.includes('\r'), 'line endings must be consistently LF');
  }

  const defined = new Set(['L', 'R']);
  const virtualChannels = new Set();
  const delayed = new Set();
  let selected = [];
  let mixedLeft = false;
  let mixedRight = false;
  let sawCopy = false;
  let sawChannel = false;
  let sawDelay = false;
  let sawGraphicEq = false;

  const lines = config.split(/\r?\n/);
  for (let index = 0; index < lines.length; index += 1) {
    const line = lines[index];
    if (line.length === 0) continue;
    assert.ok(!/^\s/.test(line), `unexpected leading whitespace on line ${index + 1}`);
    if (line.startsWith('#')) continue;

    if (line.startsWith('Copy: ')) {
      sawCopy = true;
      const assignments = line.slice('Copy: '.length).split(' ');
      assert.ok(assignments.length > 0, `empty Copy line at ${index + 1}`);
      for (const assignment of assignments) {
        const match = /^([A-Za-z][A-Za-z0-9_]*)=(.+)$/.exec(assignment);
        assert.ok(match, `invalid Copy assignment on line ${index + 1}: ${assignment}`);
        const target = match[1];
        const expression = match[2];
        for (const term of expression.split('+')) {
          assert.ok(
            /^(?:-?(?:\d+(?:\.\d+)?)(?:\*[A-Za-z][A-Za-z0-9_]*)?|-?[A-Za-z][A-Za-z0-9_]*)$/.test(term),
            `invalid Copy term on line ${index + 1}: ${term}`
          );
          const references = term.match(/[A-Za-z][A-Za-z0-9_]*/g) || [];
          for (const reference of references) {
            assert.ok(defined.has(reference), `Copy references undefined channel ${reference} on line ${index + 1}`);
          }
        }
        const references = expression.match(/[A-Za-z][A-Za-z0-9_]*/g) || [];
        const usesVirtual = references.some((reference) => virtualChannels.has(reference));
        if (target === 'L' && usesVirtual) mixedLeft = true;
        if (target === 'R' && usesVirtual) mixedRight = true;
        defined.add(target);
        if (target !== 'L' && target !== 'R' && target !== 'RMONO') {
          virtualChannels.add(target);
        }
      }
      continue;
    }

    if (line.startsWith('Channel: ')) {
      sawChannel = true;
      selected = line.slice('Channel: '.length).split(' ');
      assert.ok(selected.length > 0, `empty Channel line at ${index + 1}`);
      for (const channel of selected) {
        assert.ok(CHANNEL_NAME.test(channel), `invalid channel name on line ${index + 1}: ${channel}`);
        assert.ok(defined.has(channel), `Channel references undefined channel ${channel} on line ${index + 1}`);
      }
      continue;
    }

    if (line.startsWith('Delay: ')) {
      sawDelay = true;
      assert.ok(selected.length > 0, `Delay without a preceding Channel line at ${index + 1}`);
      const match = /^(\d+(?:\.\d+)?) ms$/.exec(line.slice('Delay: '.length));
      assert.ok(match, `invalid Delay syntax on line ${index + 1}: ${line}`);
      assert.ok(Number.isFinite(Number(match[1])));
      for (const channel of selected) delayed.add(channel);
      continue;
    }

    if (line.startsWith('GraphicEQ: ')) {
      sawGraphicEq = true;
      const pairs = line.slice('GraphicEQ: '.length).split(';').map((piece) => piece.trim());
      assert.ok(pairs.length >= 2, `GraphicEQ needs at least two points on line ${index + 1}`);
      let previousFrequency = -Infinity;
      for (const pair of pairs) {
        const match = /^(\d+(?:\.\d+)?) (-?\d+(?:\.\d+)?)$/.exec(pair);
        assert.ok(match, `invalid GraphicEQ point on line ${index + 1}: ${pair}`);
        const frequency = Number(match[1]);
        const gain = Number(match[2]);
        assert.ok(Number.isFinite(frequency) && frequency > previousFrequency, 'GraphicEQ frequencies must increase');
        assert.ok(frequency >= 20 && frequency <= 20000, 'GraphicEQ frequency out of range');
        assert.ok(Number.isFinite(gain) && gain >= -30 && gain <= 30, 'GraphicEQ gain out of range');
        previousFrequency = frequency;
      }
      continue;
    }

    assert.fail(`unexpected command line ${index + 1}: ${line}`);
  }

  assert.ok(sawCopy, 'config must contain Copy commands');
  assert.ok(sawChannel, 'config must contain Channel commands');
  assert.ok(sawDelay, 'config must contain Delay commands');
  for (const channel of virtualChannels) {
    assert.ok(delayed.has(channel), `virtual channel ${channel} was never delayed`);
  }

  return {
    virtualChannels: Array.from(virtualChannels),
    mixedLeft,
    mixedRight,
    hasGraphicEq: sawGraphicEq
  };
}

async function makeSandbox(t) {
  const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'eapo-room-test-'));
  t.after(() => fs.rm(directory, { recursive: true, force: true }));
  return {
    directory,
    configPath: path.join(directory, 'config.txt'),
    statePath: path.join(directory, 'state.json'),
    roomStatePath: path.join(directory, 'room-state.json')
  };
}

function serverOptions(sandbox, overrides = {}) {
  return {
    port: 0,
    configPath: sandbox.configPath,
    statePath: sandbox.statePath,
    roomStatePath: sandbox.roomStatePath,
    open: false,
    syncOnStart: false,
    ...overrides
  };
}

test('speed of sound, physical constants, materials, and absorption interpolation are valid', () => {
  assert.equal(HEAD_WIDTH_M, 0.155);
  assert.equal(EAR_TO_EAR_M, 0.175);
  assert.equal(HEAD_RADIUS_M, 0.0875);
  assert.equal(EAR_CANAL_LENGTH_M, 0.025);
  assert.equal(EAR_HEIGHT_M, 1.2);
  assert.equal(SPEAKER_HEIGHT_M, 1.2);
  assert.equal(HEAD_RADIUS_M, EAR_TO_EAR_M / 2);
  assert.deepEqual(Array.from(BAND_CENTERS_HZ), [125, 250, 500, 1000, 2000, 4000, 8000]);

  const expected20 = 331.3 * Math.sqrt(1 + 20 / 273.15);
  const c20 = speedOfSound(20);
  assert.ok(Math.abs(c20 - 343.2) < 0.2, `speedOfSound(20) = ${c20}`);
  assert.ok(Math.abs(c20 - expected20) < 1e-9);
  assert.equal(SPEED_OF_SOUND_DRY_20C, c20);
  assert.equal(speedOfSound(), c20);
  assert.ok(speedOfSound(0) < c20 && c20 < speedOfSound(40));
  assert.equal(speedOfSound(-100), speedOfSound(0));
  assert.equal(speedOfSound(100), speedOfSound(40));
  assert.ok(Number.isFinite(speedOfSound(Number.NaN)));

  const requiredIds = [
    'drywall', 'plaster', 'wood', 'glass', 'concrete', 'carpet', 'hardwood', 'tile', 'acousticPanel'
  ];
  for (const id of requiredIds) {
    assert.ok(MATERIALS[id], `missing material ${id}`);
  }
  for (const material of Object.values(MATERIALS)) {
    assert.ok(typeof material.id === 'string' && material.id.length > 0);
    assert.ok(typeof material.label === 'string' && material.label.length > 0);
    assert.equal(material.category, 'general');
    assert.ok(Array.isArray(material.absorption));
    assert.equal(material.absorption.length, BAND_CENTERS_HZ.length);
    for (const value of material.absorption) {
      assert.ok(Number.isFinite(value));
      assert.ok(value >= 0 && value <= 1, `absorption ${value} outside 0..1`);
    }
  }

  for (const id of requiredIds) {
    for (let index = 0; index < BAND_CENTERS_HZ.length; index += 1) {
      const actual = absorptionAtFrequency(id, BAND_CENTERS_HZ[index]);
      assert.ok(Math.abs(actual - MATERIALS[id].absorption[index]) < 1e-12);
    }
  }

  const drywallMid = absorptionAtFrequency('drywall', Math.sqrt(125 * 250));
  assert.ok(Math.abs(drywallMid - (0.29 + 0.10) / 2) < 1e-9, 'log-frequency midpoint interpolation');
  const drywallLow = absorptionAtFrequency('drywall', 250);
  const drywallHigh = absorptionAtFrequency('drywall', 500);
  const drywallMid2 = absorptionAtFrequency('drywall', Math.sqrt(250 * 500));
  assert.ok(Math.abs(drywallMid2 - (drywallLow + drywallHigh) / 2) < 1e-9);

  let previousCarpet = -Infinity;
  for (let step = 0; step <= 24; step += 1) {
    const frequency = 125 * Math.pow(2, step / 4);
    const value = absorptionAtFrequency('carpet', frequency);
    assert.ok(Number.isFinite(value) && value >= 0.001 && value <= 0.99);
    assert.ok(value >= previousCarpet - 1e-12, `carpet absorption should not fall from ${previousCarpet} to ${value}`);
    previousCarpet = value;
  }

  const fallback = absorptionAtFrequency('does-not-exist', 1000);
  assert.ok(Math.abs(fallback - absorptionAtFrequency('drywall', 1000)) < 1e-12);
  for (const frequency of [-100, 0, Number.NaN, Number.POSITIVE_INFINITY, 1e12, 'not-a-frequency']) {
    const value = absorptionAtFrequency('drywall', frequency);
    assert.ok(Number.isFinite(value) && value >= 0.001 && value <= 0.99);
  }
  assert.ok(Math.abs(absorptionAtFrequency('drywall', 10) - MATERIALS.drywall.absorption[0]) < 1e-12);
  assert.ok(
    Math.abs(absorptionAtFrequency('drywall', 100000) - MATERIALS.drywall.absorption[6]) < 1e-12
  );
});

test('ear resonance curve is finite, log-spaced, and peaks in the 2-5 kHz region', () => {
  const curve = earResonanceCurve();
  assert.equal(curve.frequencies.length, 96);
  assert.equal(curve.gainDb.length, 96);
  assertAllFinite(curve.frequencies, 'ear frequencies');
  assertAllFinite(curve.gainDb, 'ear gainDb');
  assert.ok(Math.abs(curve.frequencies[0] - 20) < 1e-9);
  assert.ok(Math.abs(curve.frequencies[curve.frequencies.length - 1] - 20000) < 1e-9);

  const expectedRatio = Math.pow(20000 / 20, 1 / 95);
  for (let index = 1; index < curve.frequencies.length; index += 1) {
    assert.ok(curve.frequencies[index] > curve.frequencies[index - 1]);
    const ratio = curve.frequencies[index] / curve.frequencies[index - 1];
    assert.ok(Math.abs(ratio - expectedRatio) < 1e-9, 'frequencies must be log-spaced');
    assert.ok(curve.gainDb[index] >= -24 && curve.gainDb[index] <= 18);
  }

  const quarterWave = speedOfSound(20) / (4 * EAR_CANAL_LENGTH_M);
  assert.ok(Math.abs(curve.quarterWaveHz - quarterWave) < 1e-9);
  assert.ok(curve.quarterWaveHz > 2000 && curve.quarterWaveHz < 5000);
  assert.ok(Array.isArray(curve.peaks) && curve.peaks.length > 0);
  for (const peak of curve.peaks) {
    assert.ok(Number.isFinite(peak.frequencyHz) && peak.frequencyHz > 0);
    assert.ok(Number.isFinite(peak.q) && peak.q > 0);
    assert.ok(Number.isFinite(peak.gainDb));
    assert.ok(typeof peak.label === 'string' && peak.label.length > 0);
  }
  assert.ok(curve.peaks.some((peak) => peak.frequencyHz >= 2000 && peak.frequencyHz <= 5000));

  let maxIndex = 0;
  for (let index = 1; index < curve.gainDb.length; index += 1) {
    if (curve.gainDb[index] > curve.gainDb[maxIndex]) maxIndex = index;
  }
  const peakFrequency = curve.frequencies[maxIndex];
  assert.ok(peakFrequency >= 2000 && peakFrequency <= 5000, `main peak at ${peakFrequency} Hz`);
  assert.ok(curve.gainDb[maxIndex] > 5);

  const warmCurve = earResonanceCurve(48, 30);
  assert.equal(warmCurve.frequencies.length, 48);
  assert.equal(warmCurve.gainDb.length, 48);
  assertAllFinite(warmCurve.gainDb, 'warm ear gainDb');
  assert.ok(warmCurve.quarterWaveHz > curve.quarterWaveHz);
  assert.equal(earResonanceCurve(1, 20).frequencies.length, 1);
});

test('normalizeRoomState clamps malformed inputs and always returns two valid speakers', () => {
  const defaults = normalizeRoomState();
  assert.deepEqual(defaults, DEFAULT_ROOM_STATE);
  assertCanonicalRoom(defaults);

  for (const input of [null, undefined, 42, 'room', true, [], [{ width: 3 }]]) {
    const normalized = normalizeRoomState(input);
    assert.deepEqual(normalized, DEFAULT_ROOM_STATE);
    assertCanonicalRoom(normalized);
  }

  const clamped = normalizeRoomState({
    width: -10,
    depth: 999,
    height: 0.2,
    temperatureC: 80,
    wallMaterial: 'unobtainium',
    floorMaterial: 42,
    ceilingMaterial: null,
    reflectionOrder: 100,
    maxReflectionTimeMs: 99999,
    listener: { x: 999, y: -5, facingDeg: 725 },
    speakers: [
      { x: -4, y: 999, gainDb: Number.POSITIVE_INFINITY, polarity: 0 },
      { x: '2.5', y: 'bad', gainDb: '4.5', polarity: -1 },
      { x: 1, y: 1 },
      { x: 2, y: 2 }
    ]
  });
  assertCanonicalRoom(clamped);
  assert.equal(clamped.width, 1.5);
  assert.equal(clamped.depth, 20);
  assert.equal(clamped.height, 1.5);
  assert.equal(clamped.temperatureC, 40);
  assert.equal(clamped.wallMaterial, 'drywall');
  assert.equal(clamped.floorMaterial, 'carpet');
  assert.equal(clamped.ceilingMaterial, 'plaster');
  assert.equal(clamped.reflectionOrder, 6);
  assert.equal(clamped.maxReflectionTimeMs, 1000);
  assert.equal(clamped.listener.x, 1.5);
  assert.equal(clamped.listener.y, 0);
  assert.equal(clamped.listener.facingDeg, 5);
  assert.equal(clamped.speakers.length, 2);
  assert.equal(clamped.speakers[0].x, 0);
  assert.equal(clamped.speakers[0].y, 20);
  assert.equal(clamped.speakers[0].gainDb, 0);
  assert.equal(clamped.speakers[0].polarity, 1);
  assert.equal(clamped.speakers[1].x, 1.5);
  assert.equal(clamped.speakers[1].y, 5);
  assert.equal(clamped.speakers[1].gainDb, 4.5);
  assert.equal(clamped.speakers[1].polarity, -1);

  const lower = normalizeRoomState({
    width: 0.2,
    depth: 0.2,
    height: 100,
    temperatureC: -10,
    reflectionOrder: -5,
    maxReflectionTimeMs: -1,
    listener: { facingDeg: -90 }
  });
  assertCanonicalRoom(lower);
  assert.equal(lower.width, 1.5);
  assert.equal(lower.height, 6);
  assert.equal(lower.temperatureC, 0);
  assert.equal(lower.reflectionOrder, 0);
  assert.equal(lower.maxReflectionTimeMs, 20);
  assert.equal(lower.listener.facingDeg, 270);

  const partial = normalizeRoomState({
    width: '7.5',
    depth: 'not-a-number',
    speaker: 'ignored',
    speakers: 'not-an-array',
    listener: null
  });
  assertCanonicalRoom(partial);
  assert.equal(partial.width, 7.5);
  assert.equal(partial.depth, 4);

  const fallbackSpeakers = normalizeRoomState({
    width: 6,
    depth: 4,
    speakers: [{}, null]
  });
  assertCanonicalRoom(fallbackSpeakers);
  assert.equal(fallbackSpeakers.speakers[0].x, 1.5);
  assert.equal(fallbackSpeakers.speakers[0].y, 1);
  assert.equal(fallbackSpeakers.speakers[1].x, 4.5);
  assert.equal(fallbackSpeakers.speakers[1].y, 1);

  const many = normalizeRoomState({
    speakers: [{ x: 1 }, { x: 2 }, { x: 3 }, { x: 4 }, { x: 5 }]
  });
  assertCanonicalRoom(many);
  assert.equal(many.speakers.length, 2);
});

test('computeRoomMetrics reports consistent geometry, RT60, and reflection counts', () => {
  const room = DEFAULT_ROOM_STATE;
  const metrics = computeRoomMetrics(room);
  assert.equal(metrics.soundSpeed, speedOfSound(room.temperatureC));
  assert.equal(metrics.temperatureC, room.temperatureC);
  assert.equal(metrics.headWidthM, HEAD_WIDTH_M);
  assert.equal(metrics.earToEarM, EAR_TO_EAR_M);
  assert.equal(metrics.earCanalLengthM, EAR_CANAL_LENGTH_M);

  const volume = room.width * room.depth * room.height;
  const surface = 2 * (room.width * room.height + room.depth * room.height + room.width * room.depth);
  assert.ok(Number.isFinite(metrics.volumeM3) && metrics.volumeM3 > 0);
  assert.ok(Number.isFinite(metrics.surfaceAreaM2) && metrics.surfaceAreaM2 > 0);
  assert.ok(Number.isFinite(metrics.meanFreePathM) && metrics.meanFreePathM > 0);
  assert.ok(Math.abs(metrics.volumeM3 - volume) < 1e-12);
  assert.ok(Math.abs(metrics.surfaceAreaM2 - surface) < 1e-12);
  assert.ok(Math.abs(metrics.meanFreePathM - (4 * volume) / surface) < 1e-12);
  assert.ok(Math.abs(metrics.reflectionRatePerSec - metrics.soundSpeed / metrics.meanFreePathM) < 1e-12);

  assert.equal(metrics.bands.length, BAND_CENTERS_HZ.length);
  assert.deepEqual(metrics.bands.map((band) => band.frequencyHz), Array.from(BAND_CENTERS_HZ));
  const numerator = 24 * Math.LN10 * metrics.volumeM3;
  for (const band of metrics.bands) {
    assert.ok(Number.isFinite(band.absorption) && band.absorption >= 0.001 && band.absorption <= 0.99);
    assert.ok(Math.abs(band.reflectionCoefficient - Math.sqrt(1 - band.absorption)) < 1e-12);
    assert.ok(Number.isFinite(band.rt60Sabine) && band.rt60Sabine > 0);
    assert.ok(Number.isFinite(band.rt60Eyring) && band.rt60Eyring > 0);
    assert.ok(band.rt60Eyring <= band.rt60Sabine + 1e-9);
    assert.ok(
      Math.abs(band.rt60Sabine - numerator / (metrics.soundSpeed * metrics.surfaceAreaM2 * band.absorption)) < 1e-9
    );
    assert.ok(
      Math.abs(
        band.rt60Eyring
        - numerator / (-metrics.soundSpeed * metrics.surfaceAreaM2 * Math.log(1 - band.absorption))
      ) < 1e-9
    );
    assert.ok(Math.abs(band.decayDbPerSec * band.rt60Sabine - 60) < 1e-9);
    assert.equal(band.reflectionRatePerSec, metrics.reflectionRatePerSec);
    assert.ok(Number.isFinite(band.reflectionsBefore60Db) && band.reflectionsBefore60Db > 0);
    assert.ok(
      Math.abs(band.reflectionsBefore60Db - band.reflectionRatePerSec * band.rt60Sabine) < 1e-9
    );
  }
  const midBand = metrics.bands.find((band) => band.frequencyHz === 1000);
  assert.ok(Math.abs(metrics.schroederHz - 2000 * Math.sqrt(midBand.rt60Sabine / metrics.volumeM3)) < 1e-9);
  assert.ok(Number.isFinite(metrics.schroederHz) && metrics.schroederHz > 0);

  const concrete = computeRoomMetrics({
    wallMaterial: 'concrete',
    floorMaterial: 'concrete',
    ceilingMaterial: 'concrete'
  });
  const panel = computeRoomMetrics({
    wallMaterial: 'acousticPanel',
    floorMaterial: 'acousticPanel',
    ceilingMaterial: 'acousticPanel'
  });
  assert.equal(concrete.volumeM3, panel.volumeM3);
  for (let index = 0; index < BAND_CENTERS_HZ.length; index += 1) {
    assert.ok(panel.bands[index].absorption > concrete.bands[index].absorption);
    assert.ok(panel.bands[index].rt60Sabine < concrete.bands[index].rt60Sabine);
    assert.ok(panel.bands[index].rt60Eyring < concrete.bands[index].rt60Eyring);
    assert.ok(panel.bands[index].reflectionsBefore60Db < concrete.bands[index].reflectionsBefore60Db);
  }

  const carpetRoom = computeRoomMetrics({
    wallMaterial: 'carpet',
    floorMaterial: 'carpet',
    ceilingMaterial: 'carpet'
  });
  const lowBand = carpetRoom.bands[0];
  const midHighBand = carpetRoom.bands.find((band) => band.frequencyHz === 4000);
  const highBand = carpetRoom.bands.find((band) => band.frequencyHz === 8000);
  assert.ok(highBand.absorption > lowBand.absorption);
  assert.ok(midHighBand.rt60Sabine < lowBand.rt60Sabine);
  assert.ok(highBand.rt60Sabine < lowBand.rt60Sabine);
  assert.ok(highBand.decayDbPerSec > lowBand.decayDbPerSec);
  assert.ok(highBand.reflectionsBefore60Db < lowBand.reflectionsBefore60Db);

  const defaultBands = metrics.bands;
  assert.ok(
    defaultBands[defaultBands.length - 1].rt60Sabine < defaultBands[0].rt60Sabine,
    'carpet floor should reduce high-frequency RT60 relative to 125 Hz'
  );

  const normalizedDefault = computeRoomMetrics(null);
  assert.deepEqual(normalizedDefault, metrics);
});

test('image-source enumeration has exact order counts, delays, sorting, filtering, and face hits', () => {
  const room = normalizeRoomState({});
  const source = { x: 1.2, y: 1.1, z: 1.0 };
  const receiver = { x: 3.1, y: 2.4, z: 1.3 };
  const soundSpeed = speedOfSound(room.temperatureC);

  const pathsOrder1 = enumerateImageSources(room, source, receiver, { maxOrder: 1, maxTimeSec: 10 });
  const orderCounts1 = new Map();
  for (const path of pathsOrder1) {
    orderCounts1.set(path.order, (orderCounts1.get(path.order) || 0) + 1);
  }
  assert.equal(orderCounts1.get(0), 1);
  assert.equal(orderCounts1.get(1), 6);
  assert.equal(pathsOrder1.length, 7);

  const pathsOrder2 = enumerateImageSources(room, source, receiver, { maxOrder: 2, maxTimeSec: 10 });
  const orderCounts2 = new Map();
  for (const path of pathsOrder2) {
    orderCounts2.set(path.order, (orderCounts2.get(path.order) || 0) + 1);
  }
  assert.equal(orderCounts2.get(0), 1);
  assert.equal(orderCounts2.get(1), 6);
  assert.equal(orderCounts2.get(2), 18);
  assert.equal(pathsOrder2.length, 25);

  const directDistance = Math.hypot(
    receiver.x - source.x,
    receiver.y - source.y,
    receiver.z - source.z
  );
  const direct = pathsOrder2.find((path) => path.order === 0);
  assert.ok(direct);
  assert.ok(Math.abs(direct.x - source.x) < 1e-12);
  assert.ok(Math.abs(direct.y - source.y) < 1e-12);
  assert.ok(Math.abs(direct.z - source.z) < 1e-12);
  assert.ok(Math.abs(direct.distanceM - directDistance) < 1e-12);
  assert.ok(Math.abs(direct.delayMs - (directDistance / soundSpeed) * 1000) < 1e-9);
  assert.deepEqual(direct.bounces, { x: 0, y: 0, z: 0 });
  assert.deepEqual(direct.hits, { wall: 0, floor: 0, ceiling: 0 });

  for (let index = 0; index < pathsOrder2.length; index += 1) {
    const path = pathsOrder2[index];
    assert.ok(Number.isInteger(path.order) && path.order >= 0);
    for (const key of ['x', 'y', 'z', 'distanceM', 'delayMs']) {
      assert.ok(Number.isFinite(path[key]), `${key} must be finite`);
    }
    assert.ok(path.distanceM > 0);
    assert.ok(path.delayMs >= 0);
    assert.ok(Math.abs(path.delayMs - (path.distanceM / soundSpeed) * 1000) < 1e-9);
    for (const axis of ['x', 'y', 'z']) {
      assert.ok(Number.isInteger(path.bounces[axis]) && path.bounces[axis] >= 0);
    }
    assert.equal(path.bounces.x + path.bounces.y + path.bounces.z, path.order);
    assert.equal(path.hits.wall, path.bounces.x + path.bounces.y);
    assert.ok(Number.isInteger(path.hits.floor) && path.hits.floor >= 0);
    assert.ok(Number.isInteger(path.hits.ceiling) && path.hits.ceiling >= 0);
    assert.equal(path.hits.floor + path.hits.ceiling, path.bounces.z);
    assert.equal(path.hits.wall + path.hits.floor + path.hits.ceiling, path.order);
    if (index > 0) {
      assert.ok(path.delayMs >= pathsOrder2[index - 1].delayMs - 1e-12, 'paths must be sorted by delay');
    }
  }

  const orderOne = pathsOrder2.filter((path) => path.order === 1);
  assert.equal(orderOne.reduce((sum, path) => sum + path.hits.floor, 0), 1);
  assert.equal(orderOne.reduce((sum, path) => sum + path.hits.ceiling, 0), 1);
  assert.equal(orderOne.reduce((sum, path) => sum + path.hits.wall, 0), 4);

  const limited = enumerateImageSources(room, source, receiver, { maxOrder: 2, maxTimeSec: 0.02 });
  assert.ok(limited.length > 1);
  assert.ok(limited.length < pathsOrder2.length);
  for (const path of limited) {
    assert.ok(path.delayMs <= 20000 + 1e-6, `filtered path delay ${path.delayMs}`);
  }
  for (let index = 1; index < limited.length; index += 1) {
    assert.ok(limited[index].delayMs >= limited[index - 1].delayMs - 1e-12);
  }
});

test('earPositions places ears symmetrically around the listener for any facing', () => {
  const centered = normalizeRoomState({ listener: { x: 2.0, y: 3.5, facingDeg: 0 } });
  const front = earPositions(centered);
  assert.equal(front.facingRad, 0);
  assert.ok(Math.abs(front.rightVec.x - 1) < 1e-12);
  assert.ok(Math.abs(front.rightVec.y) < 1e-12);
  assert.ok(Math.abs(front.left.x - (2.0 - EAR_TO_EAR_M / 2)) < 1e-12);
  assert.ok(Math.abs(front.right.x - (2.0 + EAR_TO_EAR_M / 2)) < 1e-12);
  assert.equal(front.left.y, 3.5);
  assert.equal(front.right.y, 3.5);
  assert.equal(front.left.z, EAR_HEIGHT_M);
  assert.equal(front.right.z, EAR_HEIGHT_M);

  for (const facingDeg of [0, 45, 90, 135, 180, 225, 270, 315]) {
    const room = normalizeRoomState({ listener: { x: 2.0, y: 3.5, facingDeg } });
    const ears = earPositions(room);
    const rad = (facingDeg * Math.PI) / 180;
    assert.ok(Math.abs(ears.facingRad - rad) < 1e-12);
    assert.ok(Math.abs(ears.rightVec.x - Math.cos(rad)) < 1e-12);
    assert.ok(Math.abs(ears.rightVec.y - Math.sin(rad)) < 1e-12);
    assert.ok(Math.abs((ears.left.x + ears.right.x) / 2 - 2.0) < 1e-12);
    assert.ok(Math.abs((ears.left.y + ears.right.y) / 2 - 3.5) < 1e-12);
    assert.equal(ears.left.z, EAR_HEIGHT_M);
    assert.equal(ears.right.z, EAR_HEIGHT_M);
    const span = Math.hypot(ears.right.x - ears.left.x, ears.right.y - ears.left.y);
    assert.ok(Math.abs(span - EAR_TO_EAR_M) < 1e-12);
    const offset = { x: ears.right.x - ears.left.x, y: ears.right.y - ears.left.y };
    assert.ok(
      Math.abs(offset.x * ears.rightVec.x + offset.y * ears.rightVec.y - EAR_TO_EAR_M) < 1e-12,
      'right ear must lie along rightVec'
    );
  }

  const rotated = earPositions(normalizeRoomState({ listener: { x: 2.0, y: 3.5, facingDeg: 90 } }));
  assert.ok(rotated.right.y > rotated.left.y);
  assert.ok(Math.abs(rotated.right.x - rotated.left.x) < 1e-12);
  const reversed = earPositions(normalizeRoomState({ listener: { x: 2.0, y: 3.5, facingDeg: 180 } }));
  assert.ok(reversed.right.x < reversed.left.x);
});

test('computeReflectionSummary matches image-source enumeration and ear geometry', () => {
  const room = normalizeRoomState({});
  const speakerHeightSource = (speaker) => ({
    x: speaker.x,
    y: speaker.y,
    z: SPEAKER_HEIGHT_M
  });
  const listenerCenter = { x: room.listener.x, y: room.listener.y, z: EAR_HEIGHT_M };
  const soundSpeed = speedOfSound(room.temperatureC);

  const defaultSummary = computeReflectionSummary(room);
  assert.equal(defaultSummary.maxOrder, room.reflectionOrder);
  assert.ok(Math.abs(defaultSummary.maxTimeSec - room.maxReflectionTimeMs / 1000) < 1e-12);
  let manualTotalPaths = 0;
  let manualTotalReflections = 0;
  for (let index = 0; index < room.speakers.length; index += 1) {
    const paths = enumerateImageSources(room, speakerHeightSource(room.speakers[index]), listenerCenter, {
      maxOrder: room.reflectionOrder,
      maxTimeSec: room.maxReflectionTimeMs / 1000
    });
    const reflections = paths.filter((path) => path.order > 0);
    manualTotalPaths += paths.length;
    manualTotalReflections += reflections.length;
    const summarySpeaker = defaultSummary.speakers[index];
    assert.equal(summarySpeaker.pathCount, paths.length);
    assert.equal(summarySpeaker.reflectionCount, reflections.length);
    const direct = paths.find((path) => path.order === 0);
    assert.ok(Math.abs(summarySpeaker.directDistanceM - direct.distanceM) < 1e-12);
    assert.ok(Math.abs(summarySpeaker.directDelayMs - direct.delayMs) < 1e-9);
    assert.equal(
      summarySpeaker.nearestReflectionMs === null,
      reflections.length === 0
    );
    if (reflections.length > 0) {
      assert.ok(Math.abs(summarySpeaker.nearestReflectionMs - reflections[0].delayMs) < 1e-12);
    }
  }
  assert.equal(defaultSummary.totalPaths, manualTotalPaths);
  assert.equal(defaultSummary.totalReflections, manualTotalReflections);
  const defaultByOrderSum = defaultSummary.byOrder.reduce((sum, entry) => sum + entry.count, 0);
  assert.equal(defaultByOrderSum, manualTotalReflections);
  assert.equal(
    defaultSummary.speakers.reduce((sum, speaker) => sum + speaker.pathCount, 0),
    defaultSummary.totalPaths
  );
  assert.equal(
    defaultSummary.speakers.reduce((sum, speaker) => sum + speaker.reflectionCount, 0),
    defaultSummary.totalReflections
  );

  const summary = computeReflectionSummary(room, { maxOrder: 2, maxTimeSec: 5 });
  assert.equal(summary.maxOrder, 2);
  assert.equal(summary.maxTimeSec, 5);
  assert.equal(summary.totalPaths, 50);
  assert.equal(summary.totalReflections, 48);
  assert.deepEqual(summary.byOrder, [{ order: 1, count: 12 }, { order: 2, count: 36 }]);
  assert.equal(summary.speakers.length, 2);
  for (const speakerSummary of summary.speakers) {
    const speaker = room.speakers[speakerSummary.index];
    const distance = Math.hypot(
      listenerCenter.x - speaker.x,
      listenerCenter.y - speaker.y,
      listenerCenter.z - SPEAKER_HEIGHT_M
    );
    assert.ok(Math.abs(speakerSummary.directDistanceM - distance) < 1e-12);
    assert.ok(Math.abs(speakerSummary.directDelayMs - (distance / soundSpeed) * 1000) < 1e-9);
    assert.equal(speakerSummary.pathCount, 25);
    assert.equal(speakerSummary.reflectionCount, 24);
    assert.deepEqual(speakerSummary.byOrder, [{ order: 1, count: 6 }, { order: 2, count: 18 }]);
    assert.ok(Number.isFinite(speakerSummary.nearestReflectionMs));
    assert.ok(speakerSummary.nearestReflectionMs > speakerSummary.directDelayMs);
    assert.equal(speakerSummary.byOrder.reduce((sum, entry) => sum + entry.count, 0), 24);
  }
  assert.equal(summary.ears.left.pathCount, 50);
  assert.equal(summary.ears.left.reflectionCount, 48);
  assert.equal(summary.ears.right.pathCount, 50);
  assert.equal(summary.ears.right.reflectionCount, 48);

  const directOnly = computeReflectionSummary(room, { maxOrder: 0, maxTimeSec: 5 });
  assert.equal(directOnly.maxOrder, 0);
  assert.deepEqual(directOnly.byOrder, []);
  assert.equal(directOnly.totalPaths, 2);
  assert.equal(directOnly.totalReflections, 0);
  assert.equal(directOnly.speakers.length, 2);
  for (const speakerSummary of directOnly.speakers) {
    assert.equal(speakerSummary.pathCount, 1);
    assert.equal(speakerSummary.reflectionCount, 0);
    assert.deepEqual(speakerSummary.byOrder, []);
    assert.equal(speakerSummary.nearestReflectionMs, null);
  }
  assert.equal(directOnly.ears.left.pathCount, 2);
  assert.equal(directOnly.ears.left.reflectionCount, 0);
  assert.equal(directOnly.ears.right.pathCount, 2);
  assert.equal(directOnly.ears.right.reflectionCount, 0);
});

test('synthesizeRoomResponse returns finite normalized stereo BRIR deterministically', () => {
  const room = normalizeRoomState({ listener: { facingDeg: 30 } });
  const options = {
    sampleRate: 16000,
    maxOrder: 2,
    maxTimeSec: 0.04,
    durationSec: 0.08,
    includeLateTail: true
  };
  const response = synthesizeRoomResponse(room, options);
  assert.equal(response.sampleRate, 16000);
  assert.equal(response.lengthSamples, Math.round(0.08 * 16000));
  assert.ok(response.left instanceof Float32Array);
  assert.ok(response.right instanceof Float32Array);
  assert.equal(response.left.length, response.lengthSamples);
  assert.equal(response.right.length, response.lengthSamples);
  assert.ok(Math.abs(response.durationSec - response.lengthSamples / response.sampleRate) < 1e-12);
  assertAllFinite(response.left, 'left');
  assertAllFinite(response.right, 'right');
  assert.ok(response.peakAbs > 0 && response.peakAbs <= 0.98, `peakAbs ${response.peakAbs}`);
  const observedPeak = Math.max(peakOf(response.left), peakOf(response.right));
  assert.ok(Math.abs(observedPeak - response.peakAbs) < 1e-6);
  assert.ok(Number.isFinite(response.peakTimeMsLeft) && response.peakTimeMsLeft >= 0);
  assert.ok(Number.isFinite(response.peakTimeMsRight) && response.peakTimeMsRight >= 0);
  assert.ok(response.peakTimeMsLeft <= response.durationSec * 1000 + 1e-9);
  assert.ok(response.peakTimeMsRight <= response.durationSec * 1000 + 1e-9);

  let maxDifference = 0;
  for (let index = 0; index < response.lengthSamples; index += 1) {
    maxDifference = Math.max(maxDifference, Math.abs(response.left[index] - response.right[index]));
  }
  assert.ok(maxDifference > 1e-4, 'stereo channels must differ');

  assert.ok(response.virtualChannels > 0);
  assert.ok(response.earlyPathCount > 0);
  assert.ok(response.virtualChannels >= response.earlyPathCount);
  assert.equal(response.reflectionOrder, 2);
  assert.equal(response.maxTimeSec, 0.04);
  assert.equal(response.metrics.soundSpeed, speedOfSound(room.temperatureC));
  assert.equal(response.metrics.bands.length, BAND_CENTERS_HZ.length);
  assert.ok(response.metrics.volumeM3 > 0);
  assert.ok(response.earCurve && Array.isArray(response.earCurve.peaks));
  assert.ok(response.earCurve.peaks.length > 0);
  assert.ok(Number.isFinite(response.earCurve.quarterWaveHz) && response.earCurve.quarterWaveHz > 0);

  const repeat = synthesizeRoomResponse(room, options);
  assert.equal(repeat.lengthSamples, response.lengthSamples);
  assert.equal(repeat.peakAbs, response.peakAbs);
  assert.equal(repeat.virtualChannels, response.virtualChannels);
  assert.equal(repeat.earlyPathCount, response.earlyPathCount);
  assertSamplesEqual(repeat.left, response.left, 'repeat left');
  assertSamplesEqual(repeat.right, response.right, 'repeat right');

  const defaultTail = synthesizeRoomResponse(room, {
    sampleRate: 8000,
    maxOrder: 1,
    maxTimeSec: 0.03,
    durationSec: 0.05
  });
  const defaultTailRepeat = synthesizeRoomResponse(room, {
    sampleRate: 8000,
    maxOrder: 1,
    maxTimeSec: 0.03,
    durationSec: 0.05
  });
  assertSamplesEqual(defaultTail.left, defaultTailRepeat.left, 'default tail left');
  assertSamplesEqual(defaultTail.right, defaultTailRepeat.right, 'default tail right');
});

test('synthesizeRoomResponse models left/right speaker placement via early-energy ILD', () => {
  const baseRoom = {
    width: 5,
    depth: 4,
    height: 2.7,
    temperatureC: 20,
    wallMaterial: 'drywall',
    floorMaterial: 'carpet',
    ceilingMaterial: 'plaster',
    reflectionOrder: 1,
    maxReflectionTimeMs: 60,
    listener: { x: 2.5, y: 2.8, facingDeg: 0 },
    speakers: [
      { x: 1.0, y: 1.0, gainDb: 0, polarity: 1 },
      { x: 4.0, y: 1.0, gainDb: -120, polarity: 1 }
    ]
  };
  const options = {
    sampleRate: 12000,
    maxOrder: 1,
    maxTimeSec: 0.015,
    durationSec: 0.06,
    includeLateTail: false
  };

  const leftPlaced = synthesizeRoomResponse(baseRoom, options);
  assertAllFinite(leftPlaced.left, 'left-placed left');
  assertAllFinite(leftPlaced.right, 'left-placed right');
  const leftPlacedLeftEnergy = channelEnergy(leftPlaced.left);
  const leftPlacedRightEnergy = channelEnergy(leftPlaced.right);
  assert.ok(leftPlacedLeftEnergy > leftPlacedRightEnergy, 'left speaker must favor left ear');

  const rightRoom = {
    ...baseRoom,
    speakers: [
      { x: 4.0, y: 1.0, gainDb: 0, polarity: 1 },
      { x: 1.0, y: 1.0, gainDb: -120, polarity: 1 }
    ]
  };
  const rightPlaced = synthesizeRoomResponse(rightRoom, options);
  assertAllFinite(rightPlaced.left, 'right-placed left');
  assertAllFinite(rightPlaced.right, 'right-placed right');
  const rightPlacedLeftEnergy = channelEnergy(rightPlaced.left);
  const rightPlacedRightEnergy = channelEnergy(rightPlaced.right);
  assert.ok(rightPlacedRightEnergy > rightPlacedLeftEnergy, 'right speaker must favor right ear');
});

test('synthesizeRoomResponse handles tiny rooms, order zero, and malformed input safely', () => {
  const tinyRoom = {
    width: 1.5,
    depth: 1.5,
    height: 1.5,
    temperatureC: 0,
    wallMaterial: 'concrete',
    floorMaterial: 'concrete',
    ceilingMaterial: 'concrete',
    reflectionOrder: 0,
    maxReflectionTimeMs: 20,
    listener: { x: 0.75, y: 0.75, facingDeg: 0 },
    speakers: [
      { x: 0.75, y: 0.75, gainDb: 0, polarity: -1 },
      { x: 0.75, y: 0.75, gainDb: 0, polarity: -1 }
    ]
  };
  const tiny = synthesizeRoomResponse(tinyRoom, {
    sampleRate: 8000,
    maxOrder: 0,
    maxTimeSec: 0.02,
    durationSec: 0.02,
    includeLateTail: true
  });
  assert.equal(tiny.lengthSamples, Math.round(0.02 * 8000));
  assert.ok(tiny.left instanceof Float32Array && tiny.right instanceof Float32Array);
  assert.equal(tiny.left.length, tiny.lengthSamples);
  assert.equal(tiny.right.length, tiny.lengthSamples);
  assertAllFinite(tiny.left, 'tiny left');
  assertAllFinite(tiny.right, 'tiny right');
  assert.ok(tiny.peakAbs <= 0.98);
  assert.equal(tiny.reflectionOrder, 0);
  assert.equal(tiny.maxTimeSec, 0.02);
  assert.ok(tiny.virtualChannels > 0);
  assert.ok(tiny.earlyPathCount > 0);

  const malformed = synthesizeRoomResponse(
    { width: 'bad', depth: -50, height: 0, speakers: [{}, null, {}], wallMaterial: 'missing' },
    {
      sampleRate: 8000,
      maxOrder: 0,
      maxTimeSec: 0.01,
      durationSec: 0.02,
      includeLateTail: false
    }
  );
  assert.equal(malformed.lengthSamples, Math.round(0.02 * 8000));
  assertAllFinite(malformed.left, 'malformed left');
  assertAllFinite(malformed.right, 'malformed right');
  assert.ok(malformed.peakAbs <= 0.98);
  assert.ok(malformed.reflectionOrder === 0);
  assert.equal(malformed.maxTimeSec, 0.01);
});

test('encodeStereoFloat32Wav writes a valid 32-bit IEEE float stereo WAV header and data', () => {
  const left = new Float32Array([0.25, -0.5]);
  const right = new Float32Array([-0.25, 0.5]);
  const bytes = encodeStereoFloat32Wav(left, right, 48000);
  assert.ok(bytes instanceof Uint8Array);
  assert.equal(bytes.length, 44 + 2 * 2 * 4);
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  assert.equal(asciiAt(bytes, 0, 4), 'RIFF');
  assert.equal(view.getUint32(4, true), bytes.length - 8);
  assert.equal(asciiAt(bytes, 8, 4), 'WAVE');
  assert.equal(asciiAt(bytes, 12, 4), 'fmt ');
  assert.equal(view.getUint32(16, true), 16);
  assert.equal(view.getUint16(20, true), 3, 'format tag must be IEEE float');
  assert.equal(view.getUint16(22, true), 2, 'channel count must be 2');
  assert.equal(view.getUint32(24, true), 48000);
  assert.equal(view.getUint32(28, true), 48000 * 2 * 4);
  assert.equal(view.getUint16(32, true), 2 * 4);
  assert.equal(view.getUint16(34, true), 32);
  assert.equal(asciiAt(bytes, 36, 4), 'data');
  assert.equal(view.getUint32(40, true), 2 * 2 * 4);
  const interleaved = [];
  for (let index = 0; index < 4; index += 1) {
    interleaved.push(view.getFloat32(44 + index * 4, true));
  }
  assert.deepEqual(interleaved, [0.25, -0.25, -0.5, 0.5]);
});

test('renderTestStimulus variants are deterministic, finite, and have expected lengths', () => {
  const rate = 16000;
  const click = renderTestStimulus('click', rate);
  const noise = renderTestStimulus('noise', rate);
  const sweep = renderTestStimulus('sweep', rate);
  for (const [kind, samples] of [['click', click], ['noise', noise], ['sweep', sweep]]) {
    assert.ok(samples instanceof Float32Array, `${kind} must be a Float32Array`);
    assert.ok(samples.length > 0, `${kind} must not be empty`);
    assertAllFinite(samples, kind);
    const peak = peakOf(samples);
    assert.ok(peak > 0.5 && peak <= 1, `${kind} peak ${peak}`);
  }
  assert.ok(click.length < rate * 0.05);
  assert.ok(noise.length >= rate * 0.4 && noise.length <= rate * 0.6);
  assert.ok(sweep.length >= rate * 0.9 && sweep.length <= rate * 1.1);

  assertSamplesEqual(renderTestStimulus('click', rate), click, 'click repeat');
  assertSamplesEqual(renderTestStimulus('noise', rate), noise, 'noise repeat');
  assertSamplesEqual(renderTestStimulus('sweep', rate), sweep, 'sweep repeat');
  assertSamplesEqual(renderTestStimulus('unknown', rate), click, 'unknown kind falls back to click');
  assertSamplesEqual(renderTestStimulus(undefined, rate), click, 'default kind is click');
});

test('generateRoomApoConfig emits valid, deterministic APO commands with virtual channels', () => {
  const base = generateRoomApoConfig(DEFAULT_ROOM_STATE);
  const baseInfo = validateRoomApoConfig(base);
  assert.ok(baseInfo.virtualChannels.length >= 8, 'expected at least 8 virtual channels');
  assert.ok(baseInfo.mixedLeft && baseInfo.mixedRight, 'virtual channels must mix into L and R');
  assert.ok(baseInfo.hasGraphicEq, 'ear EQ is enabled by default');
  assert.ok(base.includes('Copy:'), 'includes Copy');
  assert.ok(base.includes('Delay:'), 'includes Delay');
  assert.ok(base.includes('Channel:'), 'includes Channel');
  assert.equal(base, generateRoomApoConfig(DEFAULT_ROOM_STATE));

  const withoutEq = generateRoomApoConfig(DEFAULT_ROOM_STATE, { includeEarEq: false });
  const withoutEqInfo = validateRoomApoConfig(withoutEq);
  assert.equal(withoutEqInfo.hasGraphicEq, false);
  assert.ok(withoutEqInfo.virtualChannels.length >= 8);
  assert.notEqual(withoutEq, base);

  const bounded = generateRoomApoConfig(DEFAULT_ROOM_STATE, { maxPathsPerEar: 2 });
  const boundedInfo = validateRoomApoConfig(bounded);
  assert.ok(boundedInfo.virtualChannels.length >= 4);
  assert.ok(boundedInfo.virtualChannels.length <= 8);
  assert.ok(boundedInfo.virtualChannels.length < baseInfo.virtualChannels.length);

  const larger = generateRoomApoConfig({
    ...DEFAULT_ROOM_STATE,
    width: 8,
    depth: 6,
    height: 3.2
  });
  const largerInfo = validateRoomApoConfig(larger);
  assert.ok(largerInfo.virtualChannels.length >= 8);
  assert.notEqual(larger, base, 'dimensions must affect the generated config');

  const differentMaterials = generateRoomApoConfig({
    ...DEFAULT_ROOM_STATE,
    wallMaterial: 'acousticPanel',
    floorMaterial: 'concrete',
    ceilingMaterial: 'concrete'
  });
  const materialsInfo = validateRoomApoConfig(differentMaterials);
  assert.ok(materialsInfo.virtualChannels.length >= 8);
  assert.notEqual(differentMaterials, base, 'materials must affect the generated config');

  const malformed = generateRoomApoConfig({
    width: Number.NaN,
    depth: -99,
    height: 100,
    temperatureC: 'warm',
    wallMaterial: 'unknown',
    floorMaterial: null,
    ceilingMaterial: undefined,
    reflectionOrder: 99,
    maxReflectionTimeMs: Number.POSITIVE_INFINITY,
    listener: null,
    speakers: [{ x: -5, y: 99 }, null, null, null]
  });
  const malformedInfo = validateRoomApoConfig(malformed);
  assert.ok(malformedInfo.virtualChannels.length >= 8);
  assert.ok(!/\b(?:NaN|Infinity)\b/.test(malformed));
});

test('room API serves defaults, persists normalized PUT, survives restart, and rejects invalid bodies', async (t) => {
  const sandbox = await makeSandbox(t);
  let firstServer = await startServer(serverOptions(sandbox));
  try {
    const base = `http://127.0.0.1:${firstServer.studio.port}`;
    assert.equal(
      path.resolve(firstServer.studio.roomStatePath),
      path.resolve(sandbox.roomStatePath)
    );

    const defaultResponse = await fetch(`${base}/api/room`);
    assert.equal(defaultResponse.status, 200);
    const defaultBody = await defaultResponse.json();
    assert.deepEqual(defaultBody.room, normalizeRoomState({}));
    assertCanonicalRoom(defaultBody.room);
    assert.equal(path.resolve(defaultBody.status.statePath), path.resolve(sandbox.roomStatePath));
    assert.equal(defaultBody.status.lastWrite, null);
    assert.equal(defaultBody.status.error, null);
    await assert.rejects(fs.access(sandbox.roomStatePath), { code: 'ENOENT' });

    const headResponse = await fetch(`${base}/api/room`, { method: 'HEAD' });
    assert.equal(headResponse.status, 200);
    assert.equal(await headResponse.text(), '');

    const putInput = {
      width: 999,
      depth: -4,
      height: 2.2,
      temperatureC: 99,
      wallMaterial: 'glass',
      floorMaterial: 'not-a-material',
      ceilingMaterial: 'wood',
      reflectionOrder: 99,
      maxReflectionTimeMs: 5,
      listener: { x: -5, y: 999, facingDeg: -90 },
      speakers: [{ x: -2, y: 999, gainDb: 3.5, polarity: -1 }]
    };
    const putResponse = await fetch(`${base}/api/room`, {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(putInput)
    });
    assert.equal(putResponse.status, 200);
    const putBody = await putResponse.json();
    const expected = normalizeRoomState(putInput);
    assert.deepEqual(putBody.room, expected);
    assertCanonicalRoom(putBody.room);
    assert.equal(putBody.room.width, 20);
    assert.equal(putBody.room.depth, 1.5);
    assert.equal(putBody.room.speakers.length, 2);
    assert.equal(putBody.room.speakers[0].polarity, -1);
    assert.equal(putBody.room.floorMaterial, 'carpet');
    assert.equal(putBody.room.listener.facingDeg, 270);
    assert.equal(path.resolve(putBody.status.statePath), path.resolve(sandbox.roomStatePath));
    assert.equal(putBody.status.error, null);
    assert.equal(typeof putBody.status.lastWrite, 'string');
    assert.ok(Number.isFinite(Date.parse(putBody.status.lastWrite)));

    const persistedText = await fs.readFile(sandbox.roomStatePath, 'utf8');
    assert.equal(persistedText, JSON.stringify(expected, null, 2));
    assert.deepEqual(JSON.parse(persistedText), expected);

    for (const body of ['null', '[]', '"hello"', '42', '{bad json']) {
      const invalidResponse = await fetch(`${base}/api/room`, {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body
      });
      assert.equal(invalidResponse.status, 400, `expected 400 for body ${body}`);
      const invalidBody = await invalidResponse.json();
      assert.ok(typeof invalidBody.error === 'string' && invalidBody.error.length > 0);
    }

    const afterInvalid = await (await fetch(`${base}/api/room`)).json();
    assert.deepEqual(afterInvalid.room, expected);
  } finally {
    await firstServer.studio.close();
  }

  const restarted = await startServer(serverOptions(sandbox));
  try {
    const base = `http://127.0.0.1:${restarted.studio.port}`;
    const restartedBody = await (await fetch(`${base}/api/room`)).json();
    assert.deepEqual(restartedBody.room, normalizeRoomState({
      width: 999,
      depth: -4,
      height: 2.2,
      temperatureC: 99,
      wallMaterial: 'glass',
      floorMaterial: 'not-a-material',
      ceilingMaterial: 'wood',
      reflectionOrder: 99,
      maxReflectionTimeMs: 5,
      listener: { x: -5, y: 999, facingDeg: -90 },
      speakers: [{ x: -2, y: 999, gainDb: 3.5, polarity: -1 }]
    }));
    assert.equal(path.resolve(restartedBody.status.statePath), path.resolve(sandbox.roomStatePath));

    await fs.writeFile(sandbox.roomStatePath, '{not valid json', 'utf8');
    const corruptBody = await (await fetch(`${base}/api/room`)).json();
    assert.deepEqual(corruptBody.room, normalizeRoomState({}));
  } finally {
    await restarted.studio.close();
  }
});

test('per-speaker BRIRs, directional ear resonance, multi-channel WAV and convolution config are valid', () => {
  const room = normalizeRoomState({});
  const response = synthesizeRoomSpeakerResponses(room, { sampleRate: 48000, normalization: 'energy' });
  assert.equal(response.speakers.length, 2);
  assert.equal(response.sampleRate, 48000);
  assert.equal(response.normalization, 'energy');
  let maxEnergy = 0;
  let peak = 0;
  for (const speaker of response.speakers) {
    assert.equal(speaker.left.length, response.lengthSamples);
    assert.equal(speaker.right.length, response.lengthSamples);
    assertAllFinite(speaker.left, 'speaker.left');
    assertAllFinite(speaker.right, 'speaker.right');
    for (const channel of [speaker.left, speaker.right]) {
      let energy = 0;
      for (let index = 0; index < channel.length; index += 1) {
        const value = channel[index];
        energy += value * value;
        peak = Math.max(peak, Math.abs(value));
      }
      maxEnergy = Math.max(maxEnergy, energy);
    }
  }
  assert.ok(Math.abs(maxEnergy - 1) < 0.02, `expected unit max channel energy, got ${maxEnergy}`);
  assert.ok(peak > 0 && peak < 0.98);
  let interauralDifference = 0;
  for (let index = 0; index < response.lengthSamples; index += 1) {
    interauralDifference = Math.max(
      interauralDifference,
      Math.abs(response.speakers[0].left[index] - response.speakers[0].right[index])
    );
  }
  assert.ok(interauralDifference > 1e-4, 'speaker left/right ear responses should differ');
  const again = synthesizeRoomSpeakerResponses(room, { sampleRate: 48000, normalization: 'energy' });
  assert.deepEqual(
    Array.from(again.speakers[0].left.slice(0, 256)),
    Array.from(response.speakers[0].left.slice(0, 256))
  );

  const channels = [];
  for (const speaker of response.speakers) channels.push(speaker.left, speaker.right);
  const wav = encodeFloat32Wav(channels, 48000);
  const view = new DataView(wav.buffer, wav.byteOffset, wav.byteLength);
  assert.equal(Buffer.from(wav.slice(0, 4)).toString('ascii'), 'RIFF');
  assert.equal(view.getUint16(20, true), 3);
  assert.equal(view.getUint16(22, true), 4);
  assert.equal(view.getUint32(24, true), 48000);
  assert.equal(view.getUint16(32, true), 16);
  assert.equal(view.getUint16(34, true), 32);
  assert.equal(wav.length, 44 + response.lengthSamples * 16);

  // Front source should carry a brighter pinna cue than the same source behind
  // the listener, relative to the 1 kHz reference, while remaining subtle.
  const front = normalizeRoomState({
    listener: { x: 2.5, y: 3, facingDeg: 0 },
    speakers: [{ x: 2.5, y: 1, gainDb: 0, polarity: 1 }, { x: 2.5, y: 1, gainDb: 0, polarity: 1 }]
  });
  const back = normalizeRoomState({
    listener: { x: 2.5, y: 3, facingDeg: 180 },
    speakers: [{ x: 2.5, y: 1, gainDb: 0, polarity: 1 }, { x: 2.5, y: 1, gainDb: 0, polarity: 1 }]
  });
  const directOptions = { maxOrder: 0, includeLateTail: false, onlySpeaker: 0, durationSec: 0.12, normalize: false };
  const frontDirect = synthesizeRoomResponse(front, directOptions);
  const backDirect = synthesizeRoomResponse(back, directOptions);
  const magnitudeAt = (samples, frequency) => {
    let real = 0;
    let imag = 0;
    const omega = (2 * Math.PI * frequency) / 48000;
    for (let index = 0; index < samples.length; index += 1) {
      real += samples[index] * Math.cos(omega * index);
      imag -= samples[index] * Math.sin(omega * index);
    }
    return Math.hypot(real, imag);
  };
  const frontRatio = magnitudeAt(frontDirect.left, 6000) / magnitudeAt(frontDirect.left, 1000);
  const backRatio = magnitudeAt(backDirect.left, 6000) / magnitudeAt(backDirect.left, 1000);
  assert.ok(frontRatio > backRatio * 1.15, `front pinna cue too weak: ${frontRatio} vs ${backRatio}`);

  const config = generateRoomBrirApoConfig(room, {
    48000: 'C:/brir/room-brir-48000.wav',
    44100: 'C:/brir/room-brir-44100.wav'
  });
  assert.ok(config.includes('If: sampleRate == 44100'));
  assert.ok(config.includes('ElseIf: sampleRate == 48000'));
  assert.ok(config.includes('EndIf:'));
  assert.ok(config.includes('Convolution: C:/brir/room-brir-48000.wav'));
  assert.ok(!/\b(?:NaN|Infinity)\b/.test(config));
  assert.throws(() => generateRoomBrirApoConfig(room, {}));
});

test('room circuit can be applied to the active Equalizer APO config across room and EQ updates', async (t) => {
  const sandbox = await makeSandbox(t);
  const waitFor = async (check, message, timeout = 5000) => {
    const end = Date.now() + timeout;
    let lastError = null;
    while (Date.now() < end) {
      try {
        if (await check()) return;
      } catch (error) {
        lastError = error;
      }
      await new Promise((resolve) => setTimeout(resolve, 20));
    }
    throw new Error(message || 'Timed out waiting for condition', { cause: lastError });
  };
  const sendJson = (base, pathname, method, body) => fetch(`${base}${pathname}`, {
    method,
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body)
  });
  const eqState = {
    version: 1,
    preamp: -3,
    bypass: false,
    range: 12,
    bands: [{ id: '00000000-0000-4000-8000-000000000001', type: 'PK', frequency: 1000, gain: 2, q: 1, enabled: true }]
  };
  let server = await startServer(serverOptions(sandbox));
  try {
    assert.equal(
      path.resolve(server.studio.roomBrirBasePath),
      path.join(sandbox.directory, 'room-brir')
    );
    const base = `http://127.0.0.1:${server.studio.port}`;
    const initialRoom = await (await fetch(`${base}/api/room`)).json();
    assert.equal(initialRoom.applied, false);
    assert.equal((await (await fetch(`${base}/api/room/apply`)).json()).applied, false);

    const putState = await sendJson(base, '/api/state', 'PUT', eqState);
    assert.equal(putState.status, 202);
    await putState.arrayBuffer();
    await waitFor(async () => {
      const text = await fs.readFile(sandbox.configPath, 'utf8');
      return text.includes('Filter: ON PK Fc 1000.00 Hz Gain 2.00 dB Q 1.000')
        && !text.includes('Convolution:');
    }, 'EQ-only config was not written');

    const applyResponse = await sendJson(base, '/api/room/apply', 'PUT', { applied: true });
    assert.equal(applyResponse.status, 200);
    assert.equal((await applyResponse.json()).applied, true);
    assert.equal((await (await fetch(`${base}/api/room`)).json()).applied, true);
    const appliedFile = JSON.parse(await fs.readFile(path.join(sandbox.directory, 'room-applied.json'), 'utf8'));
    assert.deepEqual(appliedFile, { applied: true });

    let appliedConfig = '';
    await waitFor(async () => {
      appliedConfig = await fs.readFile(sandbox.configPath, 'utf8');
      return appliedConfig.includes('# Room simulation circuit')
        && appliedConfig.includes('Convolution:');
    }, 'Room circuit was not appended to the active config');
    assert.ok(appliedConfig.includes('Filter: ON PK Fc 1000.00 Hz Gain 2.00 dB Q 1.000'));
    assert.ok(appliedConfig.indexOf('Filter: ON PK') < appliedConfig.indexOf('# Room simulation circuit'));
    assert.ok(appliedConfig.includes('If: sampleRate == 44100'));
    assert.ok(appliedConfig.includes('ElseIf: sampleRate == 48000'));
    assert.ok(appliedConfig.includes('Convolution: room-brir-48000.wav'));
    assert.ok(!appliedConfig.includes('Convolution: ' + sandbox.directory));
    for (const rate of [44100, 48000, 96000, 192000]) {
      const brirPath = path.join(sandbox.directory, `room-brir-${rate}.wav`);
      const brir = await fs.readFile(brirPath);
      assert.equal(brir.toString('ascii', 0, 4), 'RIFF');
      assert.equal(brir.readUInt16LE(20), 3);
      assert.equal(brir.readUInt16LE(22), 4);
      assert.equal(brir.readUInt32LE(24), rate);
      assert.ok(brir.length > 44);
    }
    assert.ok((await (await fetch(`${base}/api/config`)).text()).includes('# Room simulation circuit'));
    const snippetResponse = await fetch(`${base}/api/room/snippet`);
    assert.equal(snippetResponse.status, 200);
    const snippet = await snippetResponse.text();
    assert.ok(snippet.includes('If: sampleRate == 44100'));
    assert.ok(snippet.includes('Convolution: room-brir-48000.wav'));
    assert.ok(!/\b(?:NaN|Infinity)\b/.test(snippet));

    const newRoom = normalizeRoomState({ width: 7, depth: 5, height: 3, temperatureC: 24, wallMaterial: 'wood' });
    const putRoom = await sendJson(base, '/api/room', 'PUT', newRoom);
    assert.equal(putRoom.status, 200);
    await waitFor(async () => {
      const text = await fs.readFile(sandbox.configPath, 'utf8');
      return text !== appliedConfig
        && text.includes('# Room 7.00 x 5.00 x 3.00 m')
        && text.includes('Convolution:');
    }, 'Applied config was not regenerated after room update');

    const bypassState = { ...eqState, bypass: true };
    const bypassPut = await sendJson(base, '/api/state', 'PUT', bypassState);
    assert.equal(bypassPut.status, 202);
    await bypassPut.arrayBuffer();
    await waitFor(async () => {
      const text = await fs.readFile(sandbox.configPath, 'utf8');
      return text.includes('Studio bypass is ON')
        && !text.includes('Convolution:')
        && !text.includes('Filter: ON PK');
    }, 'Studio bypass did not mute the room circuit');

    const unbypassPut = await sendJson(base, '/api/state', 'PUT', eqState);
    assert.equal(unbypassPut.status, 202);
    await unbypassPut.arrayBuffer();
    await waitFor(async () => {
      const text = await fs.readFile(sandbox.configPath, 'utf8');
      return text.includes('Convolution:') && text.includes('Filter: ON PK');
    }, 'Room circuit did not return after clearing bypass');

    for (const body of ['null', '[]', '"hello"', '42', '{bad json', '{}', '{"applied":"yes"}']) {
      const invalid = await fetch(`${base}/api/room/apply`, {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body
      });
      assert.equal(invalid.status, 400, `expected 400 for apply body ${body}`);
      await invalid.arrayBuffer();
    }

    const offResponse = await sendJson(base, '/api/room/apply', 'PUT', { applied: false });
    assert.equal(offResponse.status, 200);
    assert.equal((await offResponse.json()).applied, false);
    await waitFor(async () => {
      const text = await fs.readFile(sandbox.configPath, 'utf8');
      return !text.includes('# Room simulation circuit')
        && !text.includes('Convolution:')
        && text.includes('Filter: ON PK');
    }, 'Room circuit was not removed after disabling apply');

    const reapply = await sendJson(base, '/api/room/apply', 'PUT', { applied: true });
    assert.equal(reapply.status, 200);
    await reapply.arrayBuffer();
    await waitFor(async () => (await fs.readFile(sandbox.configPath, 'utf8')).includes('Convolution:'));
  } finally {
    await server.studio.close();
  }

  await fs.rm(sandbox.configPath, { force: true });
  server = await startServer(serverOptions(sandbox, { syncOnStart: true }));
  try {
    assert.equal(path.resolve(server.studio.roomAppliedPath), path.join(sandbox.directory, 'room-applied.json'));
    const base = `http://127.0.0.1:${server.studio.port}`;
    assert.equal((await (await fetch(`${base}/api/room`)).json()).applied, true);
    await waitFor(async () => {
      const text = await fs.readFile(sandbox.configPath, 'utf8');
      return text.includes('Filter: ON PK') && text.includes('Convolution:');
    }, 'Applied room circuit was not restored on server restart');
  } finally {
    await server.studio.close();
  }
});

test('default source placement centres the listener and keeps speakers equidistant', () => {
  const defaults = normalizeRoomState({});
  assert.equal(defaults.listener.x, defaults.width / 2);
  assert.equal(defaults.listener.y, defaults.depth / 2);

  for (const [width, depth] of [[5, 4], [9.5, 7.2], [20, 1.5]]) {
    const placement = defaultRoomPositions(width, depth);
    assert.equal(placement.listener.x, width / 2);
    assert.equal(placement.listener.y, depth / 2);
    assert.equal(placement.speakers.length, 2);
    assert.equal(placement.speakers[0].x + placement.speakers[1].x, width);
    assert.equal(placement.speakers[0].y, placement.speakers[1].y);
    const d0 = Math.hypot(
      placement.speakers[0].x - placement.listener.x,
      placement.speakers[0].y - placement.listener.y
    );
    const d1 = Math.hypot(
      placement.speakers[1].x - placement.listener.x,
      placement.speakers[1].y - placement.listener.y
    );
    assert.ok(d0 > 0);
    assert.ok(Math.abs(d0 - d1) < 1e-12, 'speakers must be equidistant from the listener');
  }
});

test('top-down hit testing exposes room edges and corners for direct resizing', () => {
  const room = normalizeRoomState({ width: 5, depth: 4, height: 2.7 });
  const layout = createTopDownLayout(640, 340, room);
  const rect = layout.roomRect;

  assert.deepEqual(hitTestTopDown(rect.x + rect.w, rect.y + rect.h * 0.4, 640, 340, room), {
    type: 'room-resize',
    edges: ['right']
  });
  assert.deepEqual(hitTestTopDown(rect.x + rect.w * 0.4, rect.y, 640, 340, room), {
    type: 'room-resize',
    edges: ['top']
  });
  assert.deepEqual(hitTestTopDown(rect.x, rect.y, 640, 340, room), {
    type: 'room-resize',
    edges: ['left', 'top']
  });
  assert.deepEqual(hitTestTopDown(rect.x + rect.w, rect.y + rect.h, 640, 340, room), {
    type: 'room-resize',
    edges: ['right', 'bottom']
  });

  const speakerPoint = layout.roomToCanvas(room.speakers[0].x, room.speakers[0].y);
  assert.equal(hitTestTopDown(speakerPoint.x, speakerPoint.y, 640, 340, room).type, 'speaker');
  const listenerPoint = layout.roomToCanvas(room.listener.x, room.listener.y);
  assert.equal(hitTestTopDown(listenerPoint.x, listenerPoint.y, 640, 340, room).type, 'listener');

  const resized = normalizeRoomState({ ...room, width: 8 });
  const frozen = createTopDownLayout(640, 340, resized, {
    scalePxPerM: layout.scalePxPerM,
    originX: rect.x,
    originY: rect.y
  });
  assert.equal(frozen.scalePxPerM, layout.scalePxPerM);
  assert.equal(frozen.roomRect.x, rect.x);
  assert.ok(Math.abs(frozen.roomRect.w - resized.width * layout.scalePxPerM) < 1e-9);
  const world = frozen.canvasToRoomUnclamped(frozen.roomRect.x + frozen.roomRect.w, frozen.roomRect.y);
  assert.ok(Math.abs(world.x - resized.width) < 1e-9);
});

test('3D view projects resize handles, orientation and view frustum consistently', () => {
  assert.deepEqual(normalizeView3DState(), DEFAULT_VIEW3D_STATE);
  const wrapped = normalizeView3DState({
    cameraYawDeg: 725,
    cameraPitchDeg: 200,
    zoom: 99,
    roomYawDeg: -90,
    roomPitchDeg: 450,
    roomRollDeg: 45
  });
  assert.equal(wrapped.cameraYawDeg, 5);
  assert.equal(wrapped.cameraPitchDeg, 85);
  assert.equal(wrapped.zoom, 2.6);
  assert.equal(wrapped.roomYawDeg, 270);
  assert.equal(wrapped.roomPitchDeg, 90);
  assert.equal(wrapped.roomRollDeg, 45);

  const room = normalizeRoomState({ width: 7, depth: 5.5, height: 3 });
  const views = [
    DEFAULT_VIEW3D_STATE,
    normalizeView3DState({
      cameraYawDeg: 200,
      cameraPitchDeg: -40,
      zoom: 1.8,
      roomYawDeg: 45,
      roomPitchDeg: 30,
      roomRollDeg: 70
    })
  ];
  for (const view of views) {
    const scene = buildRoomView3DScene(room, view, 640, 360);
    assert.ok(scene.faces.length === 6, 'all six room faces must project');
    assert.ok(scene.edges.length >= 12, 'room edges must project');
    assert.ok(scene.camera.distance > scene.camera.radius, 'camera stays outside the room bounds');
    assert.equal(scene.handles.length, 3);
    for (const handle of scene.handles) {
      const hit = hitTestRoom3D(handle.x, handle.y, 640, 360, room, view);
      assert.deepEqual(hit, { type: 'handle', axis: handle.axis });
      const drag = getDimensionDragVector3D(handle.axis, room, view, 640, 360);
      assert.ok(Number.isFinite(drag.dx) && Number.isFinite(drag.dy));
      assert.ok(Math.hypot(drag.dx, drag.dy) > 0.5, `${handle.axis} handle must move on screen`);
      assert.equal(scene.camera.width, 640);
      assert.equal(scene.camera.height, 360);
    }
  }
  assert.deepEqual(hitTestRoom3D(2, 2, 640, 360, room, DEFAULT_VIEW3D_STATE), { type: 'background' });
});

test('/api/state continues to work alongside the room API', async (t) => {
  const sandbox = await makeSandbox(t);
  const server = await startServer(serverOptions(sandbox));
  try {
    const base = `http://127.0.0.1:${server.studio.port}`;
    const getResponse = await fetch(`${base}/api/state`);
    assert.equal(getResponse.status, 200);
    const getBody = await getResponse.json();
    assert.equal(getBody.state.version, 1);
    assert.ok(Array.isArray(getBody.state.bands));
    assert.ok(getBody.status && typeof getBody.status === 'object');

    const putResponse = await fetch(`${base}/api/state`, {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ version: 1, preamp: -2, bypass: false, range: 12, bands: [] })
    });
    assert.equal(putResponse.status, 202);
    const putBody = await putResponse.json();
    assert.equal(putBody.state.preamp, -2);
    assert.ok(Array.isArray(putBody.state.bands));
  } finally {
    await server.studio.close();
  }
});
