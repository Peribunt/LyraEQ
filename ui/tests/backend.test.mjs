import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import crypto from 'node:crypto';
import { fileURLToPath } from 'node:url';
import { startServer } from '../server.js';
import {
  normalizeState, generateConfig, responseAt, responseCurve,
  MIN_FREQUENCY, MAX_FREQUENCY
} from '../dsp.mjs';

const UI = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const ROOT = path.resolve(UI, '..');
const SANDBOX = path.join(ROOT, 'test', 'ui-sandbox');
await fs.mkdir(SANDBOX, { recursive: true });

async function sandbox(t) {
  const directory = await fs.mkdtemp(path.join(SANDBOX, 'case-'));
  t.after(() => fs.rm(directory, { recursive: true, force: true }));
  return {
    directory,
    config: path.join(directory, 'config.txt'),
    state: path.join(directory, 'state.json')
  };
}

async function runningServer(t, paths, options = {}) {
  const server = await startServer({
    port: 0,
    configPath: paths.config,
    statePath: paths.state,
    open: false,
    ...options
  });
  t.after(() => server.studio.close());
  const base = `http://127.0.0.1:${server.studio.port}`;
  assert.notEqual(server.studio.targetPath, 'C:\\Program Files\\EqualizerAPO\\config\\config.txt');
  return { server, base };
}

async function waitFor(check, message, timeout = 10000) {
  const end = Date.now() + timeout;
  let lastError;
  while (Date.now() < end) {
    try {
      const value = await check();
      if (value) return value;
    } catch (error) { lastError = error; }
    await new Promise((resolve) => setTimeout(resolve, 20));
  }
  throw new Error(message || 'Timed out waiting for condition', { cause: lastError });
}

async function getState(base) {
  const response = await fetch(`${base}/api/state`);
  assert.equal(response.status, 200);
  return response.json();
}

function band(overrides = {}) {
  return {
    id: crypto.randomUUID(), type: 'PK', frequency: 1000,
    gain: 0, q: 1, enabled: true, ...overrides
  };
}

function state(overrides = {}) {
  return { version: 1, preamp: 0, bypass: false, range: 12, bands: [], ...overrides };
}

const originalConfig = 'Preamp: -1.5 dB\r\nFilter: ON PK Fc 80 Hz Gain -2 dB Q 1\r\n';

test('configuration uses exact Equalizer APO syntax for every supported type', () => {
  const expectations = {
    PK: 'Filter: ON PK Fc 1234.57 Hz Gain -4.25 dB Q 2.345',
    LSC: 'Filter: ON LSC Fc 1234.57 Hz Gain -4.25 dB Q 2.345',
    HSC: 'Filter: ON HSC Fc 1234.57 Hz Gain -4.25 dB Q 2.345',
    LPQ: 'Filter: ON LPQ Fc 1234.57 Hz Q 2.345',
    HPQ: 'Filter: ON HPQ Fc 1234.57 Hz Q 2.345',
    BP: 'Filter: ON BP Fc 1234.57 Hz Q 2.345',
    NO: 'Filter: ON NO Fc 1234.57 Hz Q 2.345',
    AP: 'Filter: ON AP Fc 1234.57 Hz Q 2.345'
  };
  for (const [type, expected] of Object.entries(expectations)) {
    const config = generateConfig(state({ preamp: -3, bands: [band({ type, frequency: 1234.567, gain: -4.25, q: 2.345 })] }));
    assert.ok(config.startsWith('# Equalizer APO Studio\r\n'));
    assert.ok(config.includes('Preamp: -3.00 dB\r\n'));
    assert.ok(config.includes(`${expected}\r\n`), `${type} did not generate valid syntax`);
  }
  const disabled = generateConfig(state({ bands: [band({ enabled: false, gain: 6 })] }));
  assert.ok(disabled.includes('Preamp: 0.00 dB'));
  assert.ok(!disabled.includes('Filter:'));
  const bypass = generateConfig(state({ bypass: true, preamp: 10, bands: [band({ gain: 6 })] }));
  assert.ok(!bypass.includes('Preamp:'));
  assert.ok(!bypass.includes('Filter:'));
});

test('RBJ magnitude response has the expected analog prototypes', () => {
  const pk = band({ gain: 6, q: 2 });
  assert.ok(Math.abs(responseAt(pk, 1000) - 6) < 1e-9);
  assert.ok(Math.abs(responseAt(pk, 20000)) < 0.001);

  const lowShelf = band({ type: 'LSC', frequency: 100, gain: 6, q: 0.707 });
  assert.ok(Math.abs(responseAt(lowShelf, MIN_FREQUENCY) - 6) < 0.011);
  assert.ok(Math.abs(responseAt(lowShelf, MAX_FREQUENCY)) < 1e-6);
  const highShelf = band({ type: 'HSC', frequency: 10000, gain: -6, q: 0.707 });
  assert.ok(Math.abs(responseAt(highShelf, MAX_FREQUENCY) + 6) < 0.012);
  assert.ok(Math.abs(responseAt(highShelf, MIN_FREQUENCY)) < 1e-6);

  const butterworth = Math.SQRT1_2;
  assert.ok(Math.abs(responseAt(band({ type: 'LPQ', q: butterworth }), 1000) + 3.0102999566) < 1e-8);
  assert.ok(Math.abs(responseAt(band({ type: 'HPQ', q: butterworth }), 1000) + 3.0102999566) < 1e-8);
  assert.ok(Math.abs(responseAt(band({ type: 'BP', q: 2 }), 1000)) < 1e-9);
  assert.ok(responseAt(band({ type: 'NO', q: 2 }), 1000) < -100);
  assert.ok(Math.abs(responseAt(band({ type: 'AP', q: 0.707 }), 1000)) < 1e-9);
  assert.equal(responseAt(band({ enabled: false, gain: 6 }), 1000), 0);
});

test('curve summation includes preamp and bypass remains silent', () => {
  const curve = responseCurve(state({ preamp: -3.25 }), 48000, 32);
  assert.equal(curve.length, 32);
  for (const gain of curve) assert.ok(Math.abs(gain + 3.25) < 1e-12);
  const bypass = responseCurve(state({ bypass: true, preamp: 10, bands: [band({ gain: 6 })] }), 48000, 8);
  assert.deepEqual([...bypass], [0, 0, 0, 0, 0, 0, 0, 0]);
});

test('normalization limits dangerous values without limiting band count', () => {
  const normalized = normalizeState(state({
    preamp: 500,
    range: 99,
    bands: [band({ frequency: -1, gain: 100, q: 0 })]
  }));
  assert.equal(normalized.preamp, 60);
  assert.equal(normalized.range, 12);
  assert.equal(normalized.bands[0].frequency, 20);
  assert.equal(normalized.bands[0].gain, 60);
  assert.equal(normalized.bands[0].q, 0.01);
  const many = normalizeState(state({ bands: Array.from({ length: 1000 }, () => band()) }));
  assert.equal(many.bands.length, 1000);
  assert.equal(new Set(many.bands.map((item) => item.id)).size, 1000);
});

test('HTTP API writes, coalesces, backs up, resets and restores only a sandbox config', async (t) => {
  const paths = await sandbox(t);
  await fs.writeFile(paths.config, originalConfig);
  const { base } = await runningServer(t, paths);
  const initial = await getState(base);
  assert.deepEqual(initial.state, state());
  assert.equal(initial.status.targetPath, paths.config);
  assert.equal(initial.status.backupExists, false);
  assert.equal((await fetch(`${base}/`)).status, 200);
  assert.equal((await fetch(`${base}/dsp.mjs`)).status, 200);
  assert.equal((await fetch(`${base}/missing`)).status, 404);
  assert.equal((await fetch(`${base}/api/restore-backup`, { method: 'POST' })).status, 404);

  const changed = state({ preamp: -2, range: 24, bands: [band({ frequency: 120, gain: -3, q: 0.8 })] });
  const put = await fetch(`${base}/api/state`, { method: 'PUT', body: JSON.stringify(changed) });
  assert.equal(put.status, 202);
  const accepted = await put.json();
  assert.deepEqual(accepted.state, changed);
  await waitFor(async () => {
    const text = await fs.readFile(paths.config, 'utf8');
    return text === generateConfig(changed);
  }, 'Studio config was not written');
  assert.equal(await fs.readFile(paths.backupPath || `${paths.config}.eapo-studio-backup`, 'utf8'), originalConfig);

  // A burst represents pointer-move events. Only the latest state may survive.
  let latest = changed;
  for (let index = 0; index < 12; index++) {
    latest = state({
      preamp: -2,
      range: 24,
      bands: [{ ...changed.bands[0], frequency: 120 + index, gain: -3 - index * 0.01 }]
    });
    const response = await fetch(`${base}/api/state`, { method: 'PUT', body: JSON.stringify(latest) });
    assert.equal(response.status, 202);
    await response.arrayBuffer();
  }
  await waitFor(async () => (await fs.readFile(paths.config, 'utf8')) === generateConfig(latest), 'Coalesced final state was not written');
  assert.equal(await fs.readFile(`${paths.config}.eapo-studio-backup`, 'utf8'), originalConfig);
  assert.equal(await (await fetch(`${base}/api/config`)).text(), generateConfig(latest));

  const restored = await fetch(`${base}/api/restore-backup`, { method: 'POST' });
  assert.equal(restored.status, 200);
  assert.deepEqual((await restored.json()).state, state());
  assert.equal(await fs.readFile(paths.config, 'utf8'), originalConfig);
  assert.equal(await fs.readFile(`${paths.config}.eapo-studio-backup`, 'utf8'), originalConfig);
});

test('1000 bands are accepted and written; normalized state persists across restart', async (t) => {
  const paths = await sandbox(t);
  const { base } = await runningServer(t, paths);
  const many = state({
    preamp: -6,
    range: 48,
    bands: Array.from({ length: 1000 }, (_, index) => band({
      frequency: 20 + index * 19.98,
      gain: (index % 21) - 10,
      q: 0.7 + (index % 10) * 0.1
    }))
  });
  assert.equal((generateConfig(many).match(/^Filter:/gm) || []).length, 1000);
  const response = await fetch(`${base}/api/state`, { method: 'PUT', body: JSON.stringify(many) });
  assert.equal(response.status, 202);
  assert.deepEqual((await response.json()).state, many);
  await waitFor(async () => (await fs.readFile(paths.config, 'utf8')) === generateConfig(many), '1000-band config was not written');
  assert.equal((await fs.readFile(paths.config, 'utf8')).split(/\r?\n/).filter((line) => line.startsWith('Filter:')).length, 1000);
  await waitFor(async () => {
    try { return JSON.parse(await fs.readFile(paths.state, 'utf8')); } catch { return null; }
  }, 'Studio state did not persist');
  const persisted = JSON.parse(await fs.readFile(paths.state, 'utf8'));
  assert.deepEqual(persisted, many);

  // Reset also coalesces to a valid, silent configuration.
  const reset = await fetch(`${base}/api/reset`, { method: 'POST' });
  assert.equal(reset.status, 202);
  assert.deepEqual((await reset.json()).state, state());
  await waitFor(async () => (await fs.readFile(paths.config, 'utf8')) === generateConfig(state()), 'Reset config was not written');
});

test('state can be reloaded into a fresh server without touching installed configuration', async (t) => {
  const paths = await sandbox(t);
  const first = await runningServer(t, paths);
  const saved = state({ preamp: -1, bands: [band({ frequency: 250, gain: 2, q: 1.2 })] });
  const response = await fetch(`${first.base}/api/state`, { method: 'PUT', body: JSON.stringify(saved) });
  assert.equal(response.status, 202);
  await response.arrayBuffer();
  await waitFor(async () => {
    try { return JSON.parse(await fs.readFile(paths.state, 'utf8')); } catch { return null; }
  });
  await first.server.studio.close();
  assert.deepEqual(JSON.parse(await fs.readFile(paths.state, 'utf8')), saved);
  const second = await runningServer(t, paths);
  assert.deepEqual((await getState(second.base)).state, saved);
});
