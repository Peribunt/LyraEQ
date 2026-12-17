import { responseCurve } from '../dsp.mjs';
import { initRoomSimulator } from './room-window.js';

const MIN_FREQUENCY = 20;
const MAX_FREQUENCY = 20000;
const MIN_GAIN = -60;
const MAX_GAIN = 60;
const MIN_Q = 0.01;
const MAX_Q = 100;
const SAVE_DELAY = 160;
const POLL_INTERVAL = 2000;
const BAND_TYPES = new Set(['PK', 'LSC', 'HSC', 'LPQ', 'HPQ', 'BP', 'NO', 'AP']);
const RANGES = new Set([12, 24, 48]);
const GRAPH_TICKS = [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000];

const $ = (id) => document.getElementById(id);
const elements = {
  headerBandCount: $('header-band-count'),
  headerBypassStatus: $('header-bypass-status'),
  targetPath: $('target-path'),
  writeStatus: $('write-status'),
  writeStatusDot: $('write-status-dot'),
  lastWrite: $('last-write'),
  notice: $('notice'),
  noticeText: $('notice-text'),
  noticeClose: $('notice-close'),
  graph: $('response-graph'),
  graphRangeLabel: $('graph-range-label'),
  graphRange: $('graph-range'),
  tableBody: $('bands-table-body'),
  addBand: $('add-band'),
  editorFields: $('band-editor-fields'),
  selectedBandLabel: $('selected-band-label'),
  editorEnabled: $('editor-enabled'),
  editorType: $('editor-type'),
  editorFrequency: $('editor-frequency'),
  editorGain: $('editor-gain'),
  editorQ: $('editor-q'),
  deleteBand: $('delete-band'),
  preampNumber: $('preamp-number'),
  preampSlider: $('preamp-slider'),
  masterBypass: $('master-bypass'),
  presetSelect: $('preset-select'),
  applyPreset: $('apply-preset'),
  importState: $('import-state'),
  exportState: $('export-state'),
  importFile: $('import-file'),
  copyConfig: $('copy-config'),
  resetState: $('reset-state'),
  restoreBackup: $('restore-backup'),
  openRoomSimulator: $('open-room-simulator'),
};

let state = { version: 1, bands: [], preamp: 0, bypass: false, range: 12 };
let status = {
  targetPath: 'Waiting for server',
  writable: null,
  lastWrite: null,
  error: null,
  pending: false,
  backupExists: false,
};
let selectedBandId = null;
let stateRevision = 0;
let saveTimer = null;
let saveInFlight = false;
let saveQueued = false;
let saveFailed = false;
let actionBusy = false;
let pollInFlight = false;
let connectionFailed = false;
let initialLoadFinished = false;
let lastPollError = null;
let graphFrame = 0;
let dragging = null;
const rowElements = new Map();
const context = elements.graph.getContext('2d');

const clamp = (value, min, max) => Math.min(max, Math.max(min, value));

function finiteOr(value, fallback) {
  const number = Number(value);
  return Number.isFinite(number) ? number : fallback;
}

function formatNumber(value) {
  if (!Number.isFinite(value)) return '';
  return String(Math.round(value * 1000) / 1000);
}

function formatFrequency(value) {
  if (value >= 1000) return `${formatNumber(value / 1000)}k`;
  return formatNumber(value);
}

function formatTimestamp(value) {
  if (!value) return 'Never';
  const date = new Date(value);
  return Number.isNaN(date.getTime()) ? 'Unknown' : date.toLocaleString();
}

function normalizeBand(raw) {
  const band = raw && typeof raw === 'object' ? raw : {};
  return {
    id: typeof band.id === 'string' && band.id ? band.id : crypto.randomUUID(),
    frequency: clamp(finiteOr(band.frequency, 1000), MIN_FREQUENCY, MAX_FREQUENCY),
    gain: clamp(finiteOr(band.gain, 0), MIN_GAIN, MAX_GAIN),
    q: clamp(finiteOr(band.q, 1), MIN_Q, MAX_Q),
    type: BAND_TYPES.has(band.type) ? band.type : 'PK',
    enabled: band.enabled !== false,
  };
}

function normalizeState(raw) {
  const source = raw && typeof raw === 'object' ? raw : {};
  const ids = new Set();
  const bands = (Array.isArray(source.bands) ? source.bands : []).map((item) => {
    const band = normalizeBand(item);
    while (ids.has(band.id)) band.id = crypto.randomUUID();
    ids.add(band.id);
    return band;
  });
  const range = Number(source.range);
  return {
    version: 1,
    bands,
    preamp: clamp(finiteOr(source.preamp, 0), MIN_GAIN, MAX_GAIN),
    bypass: source.bypass === true,
    range: RANGES.has(range) ? range : 12,
  };
}

function notify(message, kind = 'info') {
  elements.noticeText.textContent = message;
  elements.notice.classList.toggle('error', kind === 'error');
  elements.notice.hidden = false;
}

function closeNotice() {
  elements.notice.hidden = true;
  elements.noticeText.textContent = '';
}

function renderConnectionStatus() {
  elements.targetPath.textContent = status.targetPath || 'Unavailable';
  elements.targetPath.title = status.targetPath || 'Unavailable';
  elements.lastWrite.textContent = formatTimestamp(status.lastWrite);

  let text = 'Up to date';
  let className = 'ok';
  if (!initialLoadFinished) {
    text = 'Connecting…';
    className = '';
  } else if (connectionFailed || saveFailed || status.error) {
    text = connectionFailed ? 'Unavailable' : 'Save failed';
    className = 'error';
  } else if (status.writable === false) {
    text = 'Read-only';
    className = 'error';
  } else if (saveInFlight || saveQueued || saveTimer !== null || status.pending) {
    text = 'Writing…';
    className = 'busy';
  }
  elements.writeStatus.textContent = text;
  elements.writeStatus.className = `write-status ${className}`.trim();
  elements.writeStatusDot.className = `status-dot ${className}`.trim();
  elements.restoreBackup.hidden = !status.backupExists;
  elements.restoreBackup.disabled = actionBusy || !status.backupExists;
  elements.resetState.disabled = actionBusy;
}

function mergeStatus(next) {
  if (!next || typeof next !== 'object') return;
  const previousError = status.error;
  status = {
    targetPath: typeof next.targetPath === 'string' && next.targetPath ? next.targetPath : 'Unavailable',
    writable: typeof next.writable === 'boolean' ? next.writable : null,
    lastWrite: typeof next.lastWrite === 'string' ? next.lastWrite : null,
    error: typeof next.error === 'string' ? next.error : null,
    pending: next.pending === true,
    backupExists: next.backupExists === true,
  };
  renderConnectionStatus();
  if (status.error && status.error !== previousError) notify(status.error, 'error');
}

function getSelectedBand() {
  return state.bands.find((band) => band.id === selectedBandId) || null;
}

function getBandIndex(id) {
  return state.bands.findIndex((band) => band.id === id);
}

function setControlValue(control, value, force = false) {
  if (force || document.activeElement !== control) control.value = value;
}

function renderHeader() {
  const count = state.bands.length;
  const enabled = state.bands.filter((band) => band.enabled).length;
  elements.headerBandCount.textContent = `${count} ${count === 1 ? 'band' : 'bands'}`;
  elements.headerBandCount.title = `${enabled} enabled · ${count} total`;
  elements.headerBypassStatus.textContent = state.bypass ? 'Bypassed' : 'Active';
  elements.headerBypassStatus.classList.toggle('is-bypassed', state.bypass);
  elements.graphRangeLabel.textContent = `±${state.range} dB`;
}

function renderMasterControls(force = false) {
  setControlValue(elements.preampNumber, formatNumber(state.preamp), force);
  elements.preampSlider.value = formatNumber(state.preamp);
  elements.masterBypass.checked = state.bypass;
  elements.graphRange.value = String(state.range);
}

function createNumericInput(band, index, field, min, max, step, label) {
  const input = document.createElement('input');
  input.type = 'number';
  input.dataset.field = field;
  input.min = String(min);
  input.max = String(max);
  input.step = String(step);
  input.inputMode = 'decimal';
  input.value = formatNumber(band[field]);
  input.setAttribute('aria-label', `Band ${index + 1} ${label}`);
  return input;
}

function createBandRow(band, index) {
  const row = document.createElement('tr');
  row.className = 'band-row';
  row.dataset.bandId = band.id;
  row.tabIndex = 0;
  row.setAttribute('aria-selected', String(band.id === selectedBandId));
  row.classList.toggle('is-selected', band.id === selectedBandId);
  row.classList.toggle('is-disabled', !band.enabled);

  const numberCell = document.createElement('td');
  numberCell.textContent = String(index + 1);
  row.append(numberCell);

  const enabledCell = document.createElement('td');
  const enabled = document.createElement('input');
  enabled.type = 'checkbox';
  enabled.dataset.field = 'enabled';
  enabled.checked = band.enabled;
  enabled.setAttribute('aria-label', `Band ${index + 1} enabled`);
  enabledCell.append(enabled);
  row.append(enabledCell);

  const typeCell = document.createElement('td');
  const type = document.createElement('select');
  type.dataset.field = 'type';
  type.setAttribute('aria-label', `Band ${index + 1} filter type`);
  for (const value of BAND_TYPES) {
    const option = document.createElement('option');
    option.value = value;
    option.textContent = value;
    type.append(option);
  }
  type.value = band.type;
  typeCell.append(type);
  row.append(typeCell);

  const frequencyCell = document.createElement('td');
  frequencyCell.append(createNumericInput(band, index, 'frequency', MIN_FREQUENCY, MAX_FREQUENCY, 0.1, 'frequency in hertz'));
  row.append(frequencyCell);

  const gainCell = document.createElement('td');
  gainCell.append(createNumericInput(band, index, 'gain', MIN_GAIN, MAX_GAIN, 0.1, 'gain in decibels'));
  row.append(gainCell);

  const qCell = document.createElement('td');
  qCell.append(createNumericInput(band, index, 'q', MIN_Q, MAX_Q, 0.01, 'Q factor'));
  row.append(qCell);

  rowElements.set(band.id, row);
  return row;
}

function renderTable() {
  rowElements.clear();
  const fragment = document.createDocumentFragment();
  if (state.bands.length === 0) {
    const row = document.createElement('tr');
    row.className = 'empty-row';
    const cell = document.createElement('td');
    cell.colSpan = 6;
    cell.textContent = 'No filter bands yet. Add a band or double-click the response graph to get started.';
    row.append(cell);
    fragment.append(row);
  } else {
    state.bands.forEach((band, index) => fragment.append(createBandRow(band, index)));
  }
  elements.tableBody.replaceChildren(fragment);
}

function updateBandRow(band, force = false) {
  const row = rowElements.get(band.id);
  if (!row) return;
  row.classList.toggle('is-disabled', !band.enabled);
  const fields = row.querySelectorAll('[data-field]');
  for (const control of fields) {
    switch (control.dataset.field) {
      case 'enabled': control.checked = band.enabled; break;
      case 'type': control.value = band.type; break;
      case 'frequency': setControlValue(control, formatNumber(band.frequency), force); break;
      case 'gain': setControlValue(control, formatNumber(band.gain), force); break;
      case 'q': setControlValue(control, formatNumber(band.q), force); break;
    }
  }
}

function renderEditor(force = false) {
  const band = getSelectedBand();
  const index = band ? getBandIndex(band.id) : -1;
  elements.editorFields.disabled = !band;
  elements.deleteBand.disabled = !band;
  elements.selectedBandLabel.textContent = band ? `Band ${index + 1} · ${band.type}` : 'No band selected';
  elements.editorEnabled.checked = band ? band.enabled : false;
  elements.editorType.value = band ? band.type : 'PK';
  setControlValue(elements.editorFrequency, band ? formatNumber(band.frequency) : '', force);
  setControlValue(elements.editorGain, band ? formatNumber(band.gain) : '', force);
  setControlValue(elements.editorQ, band ? formatNumber(band.q) : '', force);
}

function selectBand(id) {
  if (selectedBandId === id) return;
  selectedBandId = id;
  for (const [bandId, row] of rowElements) {
    const selected = bandId === id;
    row.classList.toggle('is-selected', selected);
    row.setAttribute('aria-selected', String(selected));
  }
  renderEditor();
}

function renderAll(force = false) {
  renderHeader();
  renderMasterControls(force);
  renderEditor(force);
  renderTable();
  scheduleGraph();
}

function adoptState(next, persist = false) {
  state = normalizeState(next);
  if (selectedBandId && !state.bands.some((band) => band.id === selectedBandId)) selectedBandId = null;
  if (persist) touchState();
  renderAll();
}

function graphMetrics() {
  const width = elements.graph.clientWidth;
  const height = elements.graph.clientHeight;
  return {
    width,
    height,
    left: 48,
    right: Math.max(49, width - 18),
    top: 15,
    bottom: Math.max(16, height - 30),
  };
}

function frequencyToX(frequency, metrics) {
  const ratio = Math.log(clamp(frequency, MIN_FREQUENCY, MAX_FREQUENCY) / MIN_FREQUENCY) / Math.log(1000);
  return metrics.left + ratio * (metrics.right - metrics.left);
}

function xToFrequency(x, metrics) {
  const ratio = clamp((x - metrics.left) / (metrics.right - metrics.left), 0, 1);
  return MIN_FREQUENCY * Math.pow(1000, ratio);
}

function gainToY(gain, metrics) {
  const ratio = (state.range - clamp(gain, -state.range, state.range)) / (state.range * 2);
  return metrics.top + ratio * (metrics.bottom - metrics.top);
}

function yToGain(y, metrics) {
  const ratio = clamp((y - metrics.top) / (metrics.bottom - metrics.top), 0, 1);
  return state.range - ratio * state.range * 2;
}

function scheduleGraph() {
  if (!graphFrame) graphFrame = requestAnimationFrame(drawGraph);
}

function drawGraph() {
  graphFrame = 0;
  const metrics = graphMetrics();
  if (metrics.width < 100 || metrics.height < 100 || metrics.right <= metrics.left || metrics.bottom <= metrics.top) return;

  const ratio = window.devicePixelRatio || 1;
  const pixelWidth = Math.round(metrics.width * ratio);
  const pixelHeight = Math.round(metrics.height * ratio);
  if (elements.graph.width !== pixelWidth || elements.graph.height !== pixelHeight) {
    elements.graph.width = pixelWidth;
    elements.graph.height = pixelHeight;
  }
  context.setTransform(ratio, 0, 0, ratio, 0, 0);
  context.fillStyle = '#080d12';
  context.fillRect(0, 0, metrics.width, metrics.height);
  context.lineWidth = 1;
  context.font = '11px "Segoe UI", system-ui, sans-serif';

  for (let index = 0; index < GRAPH_TICKS.length; index += 1) {
    const frequency = GRAPH_TICKS[index];
    const x = frequencyToX(frequency, metrics);
    context.strokeStyle = frequency === 1000 ? '#263643' : '#18242e';
    context.beginPath();
    context.moveTo(x, metrics.top);
    context.lineTo(x, metrics.bottom);
    context.stroke();
    context.fillStyle = '#718397';
    context.textBaseline = 'top';
    context.textAlign = index === 0 ? 'left' : index === GRAPH_TICKS.length - 1 ? 'right' : 'center';
    context.fillText(formatFrequency(frequency), x, metrics.bottom + 9);
  }

  const step = state.range === 12 ? 3 : state.range === 24 ? 6 : 12;
  for (let gain = -state.range; gain <= state.range; gain += step) {
    const y = gainToY(gain, metrics);
    context.strokeStyle = gain === 0 ? '#354553' : '#1c2934';
    context.beginPath();
    context.moveTo(metrics.left, y);
    context.lineTo(metrics.right, y);
    context.stroke();
    context.fillStyle = '#718397';
    context.textAlign = 'right';
    context.textBaseline = 'middle';
    context.fillText(`${gain > 0 ? '+' : ''}${gain}`, metrics.left - 8, y);
  }

  const curve = responseCurve(state);
  const zeroY = gainToY(0, metrics);
  const firstX = frequencyToX(MIN_FREQUENCY, metrics);
  const lastX = frequencyToX(MAX_FREQUENCY, metrics);
  context.beginPath();
  for (let index = 0; index < curve.length; index += 1) {
    const x = firstX + (index / (curve.length - 1)) * (lastX - firstX);
    const y = gainToY(Number.isNaN(curve[index]) ? 0 : curve[index], metrics);
    if (index === 0) context.moveTo(x, y);
    else context.lineTo(x, y);
  }
  context.lineTo(lastX, zeroY);
  context.lineTo(firstX, zeroY);
  context.closePath();
  const fill = context.createLinearGradient(0, metrics.top, 0, metrics.bottom);
  fill.addColorStop(0, 'rgba(34, 211, 238, 0.16)');
  fill.addColorStop(0.5, 'rgba(34, 211, 238, 0.055)');
  fill.addColorStop(1, 'rgba(34, 211, 238, 0.12)');
  context.fillStyle = fill;
  context.fill();

  context.beginPath();
  for (let index = 0; index < curve.length; index += 1) {
    const x = firstX + (index / (curve.length - 1)) * (lastX - firstX);
    const y = gainToY(Number.isNaN(curve[index]) ? 0 : curve[index], metrics);
    if (index === 0) context.moveTo(x, y);
    else context.lineTo(x, y);
  }
  context.strokeStyle = '#67e8f9';
  context.lineWidth = 1.8;
  context.shadowColor = 'rgba(34, 211, 238, 0.3)';
  context.shadowBlur = 5;
  context.stroke();
  context.shadowBlur = 0;
  context.lineWidth = 1;

  const selected = getSelectedBand();
  const handles = selected ? [selected, ...state.bands.filter((band) => band.id !== selected.id)] : state.bands;
  for (const band of handles) {
    const x = frequencyToX(band.frequency, metrics);
    const y = gainToY(band.gain, metrics);
    const isSelected = band.id === selectedBandId;
    context.globalAlpha = band.enabled ? 1 : 0.5;
    context.beginPath();
    context.arc(x, y, isSelected ? 8 : 6.5, 0, Math.PI * 2);
    context.fillStyle = '#091219';
    context.fill();
    context.strokeStyle = isSelected ? '#fbbf24' : band.enabled ? '#a5f3fc' : '#647487';
    context.lineWidth = isSelected ? 2.2 : 1.5;
    context.stroke();
    context.beginPath();
    context.arc(x, y, 2, 0, Math.PI * 2);
    context.fillStyle = isSelected ? '#fbbf24' : band.enabled ? '#67e8f9' : '#647487';
    context.fill();
  }
  context.globalAlpha = 1;
}

function graphPoint(event) {
  const rect = elements.graph.getBoundingClientRect();
  return { x: event.clientX - rect.left, y: event.clientY - rect.top };
}

function bandAtPoint(x, y) {
  const metrics = graphMetrics();
  const selected = getSelectedBand();
  const ordered = selected ? [selected, ...state.bands.filter((band) => band.id !== selected.id)] : [...state.bands].reverse();
  for (const band of ordered) {
    const bandX = frequencyToX(band.frequency, metrics);
    const bandY = gainToY(band.gain, metrics);
    if (Math.hypot(x - bandX, y - bandY) <= 12) return band;
  }
  return null;
}

function readNumericInput(input, min, max) {
  if (input.value.trim() === '') {
    input.setAttribute('aria-invalid', 'true');
    return null;
  }
  const value = input.valueAsNumber;
  if (!Number.isFinite(value)) {
    input.setAttribute('aria-invalid', 'true');
    return null;
  }
  const normalized = clamp(value, min, max);
  if (normalized !== value) input.value = formatNumber(normalized);
  input.removeAttribute('aria-invalid');
  return normalized;
}

function touchState() {
  stateRevision += 1;
  saveFailed = false;
  scheduleSave();
}

const UNDO_LIMIT = 100;
const UNDO_COALESCE_MS = 600;
const undoStack = [];
let undoCoalesceKey = null;
let undoCoalesceUntil = 0;
let dragUndo = null;

function snapshotEqState() {
  return {
    bands: structuredClone(state.bands),
    preamp: state.preamp,
    bypass: state.bypass,
    selectedBandId,
  };
}

function pushUndoSnapshot(snapshot) {
  undoStack.push(snapshot);
  if (undoStack.length > UNDO_LIMIT) undoStack.shift();
}

function resetUndoCoalescing() {
  undoCoalesceKey = null;
  undoCoalesceUntil = 0;
}

function recordUndo(key = null) {
  if (dragUndo) {
    if (!dragUndo.recorded) {
      pushUndoSnapshot(dragUndo.snapshot);
      dragUndo.recorded = true;
      resetUndoCoalescing();
    }
    return;
  }
  const now = performance.now();
  if (key && key === undoCoalesceKey && now < undoCoalesceUntil) {
    undoCoalesceUntil = now + UNDO_COALESCE_MS;
    return;
  }
  pushUndoSnapshot(snapshotEqState());
  if (key) {
    undoCoalesceKey = key;
    undoCoalesceUntil = now + UNDO_COALESCE_MS;
  } else {
    resetUndoCoalescing();
  }
}

function beginDragUndo() {
  dragUndo = { snapshot: snapshotEqState(), recorded: false };
  resetUndoCoalescing();
}

function endDragUndo() {
  dragUndo = null;
}

function undoLastChange() {
  const snapshot = undoStack.pop();
  if (!snapshot) return false;
  resetUndoCoalescing();
  const restored = normalizeState({
    ...state,
    bands: snapshot.bands,
    preamp: snapshot.preamp,
    bypass: snapshot.bypass,
  });
  state = restored;
  selectedBandId = state.bands.some((band) => band.id === snapshot.selectedBandId)
    ? snapshot.selectedBandId
    : null;
  touchState();
  renderAll(true);
  notify('Undid the last EQ change.');
  return true;
}

function scheduleSave(delay = SAVE_DELAY) {
  clearTimeout(saveTimer);
  saveTimer = setTimeout(() => {
    saveTimer = null;
    void flushSave();
  }, delay);
  renderConnectionStatus();
}

async function flushSave() {
  if (saveInFlight) {
    saveQueued = true;
    return;
  }
  const revision = stateRevision;
  const snapshot = structuredClone(state);
  saveInFlight = true;
  saveQueued = false;
  renderConnectionStatus();
  try {
    const response = await fetch('/api/state', {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(snapshot),
      cache: 'no-store',
    });
    if (!response.ok) throw new Error(`Saving configuration failed (${response.status})`);
    const payload = await response.json();
    saveFailed = false;
    mergeStatus(payload.status);
    if (revision === stateRevision && payload.state) adoptState(payload.state);
  } catch (error) {
    saveFailed = true;
    notify(error.message || 'Saving configuration failed', 'error');
  } finally {
    saveInFlight = false;
    if (saveQueued || revision !== stateRevision) scheduleSave(0);
    else renderConnectionStatus();
  }
}

function onBandEdited(band) {
  touchState();
  renderHeader();
  renderEditor();
  updateBandRow(band);
  scheduleGraph();
}

function distributedFrequencies(count) {
  if (count <= 0) return [];
  if (count === 1) return [1000];
  const ratio = MAX_FREQUENCY / MIN_FREQUENCY;
  return Array.from({ length: count }, (_, index) => MIN_FREQUENCY * Math.pow(ratio, index / (count - 1)));
}

function addBand(frequency, gain) {
  const distribute = frequency === undefined && gain === undefined;
  recordUndo();
  const band = normalizeBand({
    id: crypto.randomUUID(),
    frequency: distribute ? 1000 : frequency,
    gain: distribute ? 0 : gain,
    q: 1,
    type: 'PK',
    enabled: true,
  });
  state.bands.push(band);
  if (distribute) {
    const frequencies = distributedFrequencies(state.bands.length);
    state.bands.forEach((item, index) => { item.frequency = frequencies[index]; });
  }
  selectedBandId = band.id;
  touchState();
  renderAll();
}

function deleteSelectedBand() {
  const index = getBandIndex(selectedBandId);
  if (index < 0) return;
  recordUndo();
  state.bands.splice(index, 1);
  selectedBandId = state.bands[index]?.id || state.bands[index - 1]?.id || null;
  touchState();
  renderAll();
}

const presetFactories = {
  flat: () => [],
  bass: () => [
    normalizeBand({ frequency: 85, gain: 4.5, q: 0.7, type: 'LSC', enabled: true }),
    normalizeBand({ frequency: 180, gain: 2, q: 1, type: 'PK', enabled: true }),
  ],
  vocal: () => [
    normalizeBand({ frequency: 300, gain: -1.5, q: 1.1, type: 'PK', enabled: true }),
    normalizeBand({ frequency: 2400, gain: 3, q: 0.9, type: 'PK', enabled: true }),
    normalizeBand({ frequency: 4500, gain: 1.5, q: 1.2, type: 'PK', enabled: true }),
  ],
  loudness: () => [
    normalizeBand({ frequency: 90, gain: 4, q: 0.7, type: 'LSC', enabled: true }),
    normalizeBand({ frequency: 8500, gain: 2.5, q: 0.7, type: 'HSC', enabled: true }),
  ],
  room: () => [
    normalizeBand({ frequency: 55, gain: -3, q: 2.5, type: 'PK', enabled: true }),
    normalizeBand({ frequency: 110, gain: -2.5, q: 2, type: 'PK', enabled: true }),
    normalizeBand({ frequency: 240, gain: -2, q: 1.4, type: 'PK', enabled: true }),
  ],
};

function applyPreset() {
  const factory = presetFactories[elements.presetSelect.value] || presetFactories.flat;
  recordUndo();
  state.bands = factory();
  state.preamp = 0;
  selectedBandId = null;
  touchState();
  renderAll();
}

async function copyText(text) {
  if (navigator.clipboard?.writeText) {
    try {
      await navigator.clipboard.writeText(text);
      return;
    } catch {
      // Fall through to the legacy local-file compatible copy path.
    }
  }
  const textarea = document.createElement('textarea');
  textarea.value = text;
  textarea.setAttribute('readonly', '');
  textarea.style.position = 'fixed';
  textarea.style.left = '-9999px';
  document.body.append(textarea);
  textarea.select();
  const copied = document.execCommand('copy');
  textarea.remove();
  if (!copied) throw new Error('Clipboard access was unavailable');
}

async function copyGeneratedConfig() {
  elements.copyConfig.disabled = true;
  try {
    const response = await fetch('/api/config', { cache: 'no-store' });
    if (!response.ok) throw new Error(`Reading generated config failed (${response.status})`);
    await copyText(await response.text());
    notify('Generated configuration copied to the clipboard.');
  } catch (error) {
    notify(error.message || 'Could not copy generated config', 'error');
  } finally {
    elements.copyConfig.disabled = false;
  }
}

async function performServerAction(path) {
  actionBusy = true;
  clearTimeout(saveTimer);
  saveTimer = null;
  saveQueued = false;
  const revision = ++stateRevision;
  const before = snapshotEqState();
  renderConnectionStatus();
  try {
    const response = await fetch(path, { method: 'POST', cache: 'no-store' });
    if (!response.ok) throw new Error(`Server action failed (${response.status})`);
    const payload = await response.json();
    mergeStatus(payload.status);
    if (revision === stateRevision && payload.state) {
      const next = normalizeState(payload.state);
      const changed = before.preamp !== next.preamp
        || before.bypass !== next.bypass
        || JSON.stringify(before.bands) !== JSON.stringify(next.bands);
      if (changed) {
        pushUndoSnapshot(before);
        resetUndoCoalescing();
      }
      adoptState(payload.state);
    }
    saveFailed = false;
  } catch (error) {
    saveFailed = true;
    notify(error.message || 'Server action failed', 'error');
  } finally {
    actionBusy = false;
    renderConnectionStatus();
    if (revision !== stateRevision && !saveInFlight && saveTimer === null) scheduleSave(0);
  }
}

async function importStateFile(file) {
  if (!file) return;
  try {
    const parsed = JSON.parse(await file.text());
    if (!parsed || typeof parsed !== 'object' || parsed.version !== 1 || !Array.isArray(parsed.bands)) {
      throw new Error('The selected file is not a valid Equalizer APO Studio preset');
    }
    recordUndo();
    adoptState(parsed, true);
    notify(`Imported ${state.bands.length} ${state.bands.length === 1 ? 'band' : 'bands'} from ${file.name}.`);
  } catch (error) {
    notify(error.message || 'Could not import the selected preset', 'error');
  }
}

function exportStateFile() {
  const blob = new Blob([JSON.stringify(state, null, 2)], { type: 'application/json' });
  const url = URL.createObjectURL(blob);
  const link = document.createElement('a');
  link.href = url;
  link.download = 'equalizer-apo-studio-preset.json';
  document.body.append(link);
  link.click();
  link.remove();
  setTimeout(() => URL.revokeObjectURL(url), 0);
  notify('Preset exported as a local JSON file.');
}

function handleEditorNumeric(field, min, max) {
  const band = getSelectedBand();
  if (!band) return;
  const input = elements[`editor${field[0].toUpperCase()}${field.slice(1)}`];
  const value = readNumericInput(input, min, max);
  if (value === null || value === band[field]) return;
  recordUndo(`editor-${band.id}-${field}`);
  band[field] = value;
  onBandEdited(band);
}

function bindEditorEvents() {
  elements.editorEnabled.addEventListener('change', () => {
    const band = getSelectedBand();
    if (!band) return;
    recordUndo();
    band.enabled = elements.editorEnabled.checked;
    onBandEdited(band);
  });
  elements.editorType.addEventListener('change', () => {
    const band = getSelectedBand();
    if (!band || !BAND_TYPES.has(elements.editorType.value)) return;
    recordUndo();
    band.type = elements.editorType.value;
    onBandEdited(band);
  });
  elements.editorFrequency.addEventListener('input', () => handleEditorNumeric('frequency', MIN_FREQUENCY, MAX_FREQUENCY));
  elements.editorGain.addEventListener('input', () => handleEditorNumeric('gain', MIN_GAIN, MAX_GAIN));
  elements.editorQ.addEventListener('input', () => handleEditorNumeric('q', MIN_Q, MAX_Q));
  const commitEditor = () => { resetUndoCoalescing(); renderEditor(true); };
  elements.editorFrequency.addEventListener('change', commitEditor);
  elements.editorGain.addEventListener('change', commitEditor);
  elements.editorQ.addEventListener('change', commitEditor);
}

function bindTableEvents() {
  elements.tableBody.addEventListener('click', (event) => {
    const row = event.target.closest('tr[data-band-id]');
    if (row) selectBand(row.dataset.bandId);
  });

  elements.tableBody.addEventListener('input', (event) => {
    const control = event.target;
    const row = control.closest('tr[data-band-id]');
    if (!row || !['frequency', 'gain', 'q'].includes(control.dataset.field)) return;
    const band = state.bands.find((item) => item.id === row.dataset.bandId);
    if (!band) return;
    selectBand(band.id);
    const limits = control.dataset.field === 'frequency'
      ? [MIN_FREQUENCY, MAX_FREQUENCY]
      : control.dataset.field === 'gain' ? [MIN_GAIN, MAX_GAIN] : [MIN_Q, MAX_Q];
    const value = readNumericInput(control, limits[0], limits[1]);
    if (value === null || value === band[control.dataset.field]) return;
    recordUndo(`table-${band.id}-${control.dataset.field}`);
    band[control.dataset.field] = value;
    onBandEdited(band);
  });

  elements.tableBody.addEventListener('change', (event) => {
    const control = event.target;
    const row = control.closest('tr[data-band-id]');
    if (!row) return;
    const band = state.bands.find((item) => item.id === row.dataset.bandId);
    if (!band) return;
    selectBand(band.id);
    if (['frequency', 'gain', 'q'].includes(control.dataset.field)) {
      resetUndoCoalescing();
      updateBandRow(band, true);
      renderEditor(true);
    } else if (control.dataset.field === 'enabled') {
      recordUndo();
      band.enabled = control.checked;
      onBandEdited(band);
    } else if (control.dataset.field === 'type' && BAND_TYPES.has(control.value)) {
      recordUndo();
      band.type = control.value;
      onBandEdited(band);
    }
  });
}

function bindGraphEvents() {
  elements.graph.addEventListener('pointerdown', (event) => {
    if (event.button !== 0) return;
    const point = graphPoint(event);
    const band = bandAtPoint(point.x, point.y);
    if (!band) return;
    selectBand(band.id);
    beginDragUndo();
    dragging = { id: band.id, pointerId: event.pointerId };
    elements.graph.setPointerCapture(event.pointerId);
    elements.graph.style.cursor = 'grabbing';
    event.preventDefault();
  });

  elements.graph.addEventListener('pointermove', (event) => {
    const point = graphPoint(event);
    if (dragging && dragging.pointerId === event.pointerId) {
      const band = state.bands.find((item) => item.id === dragging.id);
      if (!band) return;
      const metrics = graphMetrics();
      const frequency = xToFrequency(point.x, metrics);
      const gain = yToGain(point.y, metrics);
      if (frequency !== band.frequency || gain !== band.gain) {
        recordUndo();
        band.frequency = frequency;
        band.gain = gain;
        onBandEdited(band);
      }
      return;
    }
    elements.graph.style.cursor = bandAtPoint(point.x, point.y) ? 'grab' : 'crosshair';
  });

  const endDrag = (event) => {
    if (!dragging || dragging.pointerId !== event.pointerId) return;
    if (elements.graph.hasPointerCapture(event.pointerId)) elements.graph.releasePointerCapture(event.pointerId);
    dragging = null;
    endDragUndo();
    elements.graph.style.cursor = 'crosshair';
  };
  elements.graph.addEventListener('pointerup', endDrag);
  elements.graph.addEventListener('pointercancel', endDrag);
  elements.graph.addEventListener('pointerleave', () => {
    if (!dragging) elements.graph.style.cursor = 'crosshair';
  });

  elements.graph.addEventListener('wheel', (event) => {
    const point = graphPoint(event);
    const band = bandAtPoint(point.x, point.y);
    if (!band) return;
    event.preventDefault();
    selectBand(band.id);
    const q = clamp(band.q * Math.exp(-event.deltaY * 0.002), MIN_Q, MAX_Q);
    if (q !== band.q) {
      recordUndo(`wheel-${band.id}`);
      band.q = q;
      onBandEdited(band);
    }
  }, { passive: false });

  elements.graph.addEventListener('dblclick', (event) => {
    const point = graphPoint(event);
    const metrics = graphMetrics();
    if (point.x < metrics.left || point.x > metrics.right || point.y < metrics.top || point.y > metrics.bottom) return;
    addBand(xToFrequency(point.x, metrics), yToGain(point.y, metrics));
  });
}

function bindEvents() {
  elements.noticeClose.addEventListener('click', closeNotice);
  elements.addBand.addEventListener('click', () => addBand());
  elements.deleteBand.addEventListener('click', deleteSelectedBand);
  elements.applyPreset.addEventListener('click', applyPreset);
  elements.importState.addEventListener('click', () => {
    elements.importFile.value = '';
    elements.importFile.click();
  });
  elements.importFile.addEventListener('change', () => void importStateFile(elements.importFile.files[0]));
  elements.exportState.addEventListener('click', exportStateFile);
  elements.copyConfig.addEventListener('click', () => void copyGeneratedConfig());
  elements.resetState.addEventListener('click', () => {
    if (window.confirm('Reset all bands and master settings? This replaces the current configuration.')) {
      void performServerAction('/api/reset');
    }
  });
  elements.restoreBackup.addEventListener('click', () => {
    if (window.confirm('Restore the server backup? This replaces the current configuration.')) {
      void performServerAction('/api/restore-backup');
    }
  });

  elements.preampNumber.addEventListener('input', () => {
    const value = readNumericInput(elements.preampNumber, MIN_GAIN, MAX_GAIN);
    if (value === null || value === state.preamp) return;
    recordUndo('preamp-number');
    state.preamp = value;
    touchState();
    elements.preampSlider.value = formatNumber(value);
    scheduleGraph();
  });
  elements.preampNumber.addEventListener('change', () => { resetUndoCoalescing(); renderMasterControls(true); });
  elements.preampSlider.addEventListener('input', () => {
    const value = clamp(elements.preampSlider.valueAsNumber, MIN_GAIN, MAX_GAIN);
    if (value === state.preamp) return;
    recordUndo('preamp-slider');
    state.preamp = value;
    elements.preampNumber.value = formatNumber(value);
    touchState();
    scheduleGraph();
  });
  elements.preampSlider.addEventListener('change', () => resetUndoCoalescing());
  elements.masterBypass.addEventListener('change', () => {
    recordUndo();
    state.bypass = elements.masterBypass.checked;
    touchState();
    renderHeader();
    scheduleGraph();
  });
  elements.graphRange.addEventListener('change', () => {
    const range = Number(elements.graphRange.value);
    if (!RANGES.has(range) || range === state.range) return;
    state.range = range;
    touchState();
    renderHeader();
    scheduleGraph();
  });

  document.addEventListener('keydown', (event) => {
    if (event.defaultPrevented) return;
    if (event.target instanceof Element && event.target.closest('#room-simulator')) return;
    if ((event.ctrlKey || event.metaKey) && !event.altKey && !event.shiftKey && event.key.toLowerCase() === 'z') {
      if (undoLastChange()) event.preventDefault();
      return;
    }
    if (event.key !== 'Delete') return;
    const target = event.target;
    if (target instanceof HTMLElement && (['INPUT', 'TEXTAREA', 'SELECT'].includes(target.tagName) || target.isContentEditable)) return;
    if (getSelectedBand()) {
      event.preventDefault();
      deleteSelectedBand();
    }
  });

  bindEditorEvents();
  bindTableEvents();
  bindGraphEvents();
}

async function pollStatus() {
  if (pollInFlight) return;
  pollInFlight = true;
  try {
    const response = await fetch('/api/state', { cache: 'no-store' });
    if (!response.ok) throw new Error(`Status request failed (${response.status})`);
    const payload = await response.json();
    mergeStatus(payload.status);
    connectionFailed = false;
    lastPollError = null;
  } catch (error) {
    connectionFailed = true;
    if (error.message !== lastPollError) notify(error.message || 'Status request failed', 'error');
    lastPollError = error.message;
  } finally {
    pollInFlight = false;
    renderConnectionStatus();
  }
}

async function initialize() {
  try {
    const response = await fetch('/api/state', { cache: 'no-store' });
    if (!response.ok) throw new Error(`Initial state request failed (${response.status})`);
    const payload = await response.json();
    mergeStatus(payload.status);
    adoptState(payload.state);
    connectionFailed = false;
    lastPollError = null;
  } catch (error) {
    connectionFailed = true;
    lastPollError = error.message;
    notify(error.message || 'Could not load initial state', 'error');
  } finally {
    initialLoadFinished = true;
    renderConnectionStatus();
    setInterval(() => void pollStatus(), POLL_INTERVAL);
  }
}

renderHeader();
renderMasterControls();
renderEditor();
renderTable();
bindEvents();
initRoomSimulator({ trigger: elements.openRoomSimulator });
const resizeObserver = new ResizeObserver(scheduleGraph);
resizeObserver.observe(elements.graph.parentElement);
scheduleGraph();
void initialize();
