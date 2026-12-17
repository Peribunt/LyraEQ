/*
 * Equalizer APO Studio room simulator window.
 * Self-contained modal UI built on the Wave-1 room modules:
 * room-data, room-acoustics, room-audio, room-config, room-topdown, room-charts.
 */

import {
  MATERIALS,
  normalizeRoomState,
  defaultRoomPositions,
  computeRoomMetrics,
  earResonanceCurve,
  MIN_ROOM_DIMENSION_M,
  MAX_ROOM_DIMENSION_M,
  MIN_ROOM_HEIGHT_M,
  MAX_ROOM_HEIGHT_M
} from './room-data.mjs';
import { computeReflectionSummary } from './room-acoustics.mjs';
import {
  synthesizeRoomResponse,
  encodeStereoFloat32Wav,
  renderTestStimulus
} from './room-audio.mjs';
import {
  createTopDownLayout,
  drawRoomTopDown,
  hitTestTopDown
} from './room-topdown.mjs';
import {
  DEFAULT_VIEW3D_STATE,
  normalizeView3DState,
  drawRoomView3D,
  hitTestRoom3D,
  getDimensionDragVector3D
} from './room-view3d.mjs';
import {
  drawEarResonanceChart,
  drawDecayChart,
  drawReflectionOrderChart
} from './room-charts.mjs';

const MODAL_ID = 'room-simulator';
const SAVE_DEBOUNCE_MS = 400;
const PLAYBACK_GAIN = 0.35;
const TOPDOWN_FALLBACK = { width: 640, height: 340 };
const VIEW3D_FALLBACK = { width: 640, height: 360 };
const CHART_FALLBACK = { width: 420, height: 170 };
const SAVE_ENDPOINT = '/api/room';

let controller = null;

function finiteOr(value, fallback = 0) {
  const number = Number(value);
  return Number.isFinite(number) ? number : fallback;
}

function fixed(value, digits) {
  const number = finiteOr(value, 0);
  return number.toFixed(digits);
}

function formatHz(value) {
  const hz = finiteOr(value, 0);
  if (!(hz > 0)) return '--';
  if (hz >= 1000) return `${(hz / 1000).toFixed(2)} kHz`;
  return `${Math.round(hz)} Hz`;
}

function formatInputNumber(value) {
  const rounded = Math.round(finiteOr(value, 0) * 1000) / 1000;
  return String(Object.is(rounded, -0) ? 0 : rounded);
}

function roundToCm(value) {
  return Math.round(finiteOr(value, 0) * 100) / 100;
}

function resizeCursorForEdges(edges) {
  const list = Array.isArray(edges) ? edges : [];
  const horizontal = list.includes('left') && !list.includes('right');
  const horizontalRight = list.includes('right') && !list.includes('left');
  const vertical = list.includes('top') && !list.includes('bottom');
  const verticalBottom = list.includes('bottom') && !list.includes('top');
  if ((horizontal && vertical) || (horizontalRight && verticalBottom)) return 'nwse-resize';
  if ((horizontalRight && vertical) || (horizontal && verticalBottom)) return 'nesw-resize';
  if (list.includes('left') || list.includes('right')) return 'ew-resize';
  if (list.includes('top') || list.includes('bottom')) return 'ns-resize';
  return 'grab';
}

function roomKey(roomState) {
  return JSON.stringify(roomState);
}

function measureCanvas(canvas, fallbackWidth, fallbackHeight) {
  let left = 0;
  let top = 0;
  let width = 0;
  let height = 0;
  if (canvas && typeof canvas.getBoundingClientRect === 'function') {
    const rect = canvas.getBoundingClientRect();
    if (rect) {
      left = finiteOr(rect.left, 0);
      top = finiteOr(rect.top, 0);
      width = finiteOr(rect.width, 0);
      height = finiteOr(rect.height, 0);
    }
  }
  if (!(width > 0) && canvas && canvas.clientWidth > 0) width = canvas.clientWidth;
  if (!(height > 0) && canvas && canvas.clientHeight > 0) height = canvas.clientHeight;
  if (!(width > 0)) width = fallbackWidth;
  if (!(height > 0)) height = fallbackHeight;
  return {
    left,
    top,
    width: Math.max(1, Math.round(width)),
    height: Math.max(1, Math.round(height))
  };
}

function prepareCanvas(canvas, fallbackWidth, fallbackHeight) {
  if (!canvas || typeof canvas.getContext !== 'function') return null;
  const size = measureCanvas(canvas, fallbackWidth, fallbackHeight);
  const dpr = typeof window !== 'undefined' && Number.isFinite(window.devicePixelRatio) && window.devicePixelRatio > 0
    ? window.devicePixelRatio
    : 1;
  const backingWidth = Math.max(1, Math.round(size.width * dpr));
  const backingHeight = Math.max(1, Math.round(size.height * dpr));
  if (canvas.width !== backingWidth) canvas.width = backingWidth;
  if (canvas.height !== backingHeight) canvas.height = backingHeight;
  const ctx = canvas.getContext('2d');
  if (!ctx) return null;
  if (typeof ctx.setTransform === 'function') ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  return { ctx, width: size.width, height: size.height, dpr };
}

function markup() {
  return `
    <div class="room-dialog" role="document" tabindex="-1">
      <header class="room-header">
        <div class="room-heading">
          <h2 id="room-title">Room simulator</h2>
          <p class="room-subtitle">Shoebox room acoustics, early reflections and BRIR preview</p>
        </div>
        <div class="room-header-actions">
          <span id="room-save-status" class="room-status" role="status" aria-live="polite">Loading...</span>
          <button id="room-close" class="room-button" type="button">Close</button>
        </div>
      </header>
      <div class="room-body">
        <div class="room-columns">
          <section class="room-panel room-panel-setup" aria-labelledby="room-setup-title">
            <div class="room-panel-header">
              <h3 id="room-setup-title">Room geometry and sources</h3>
              <span class="room-hint">Drag room edges or corners to resize (resets listener to centre and speakers to symmetric defaults); drag speakers A/B or the listener on the plan</span>
            </div>
            <div class="room-field-grid">
              <label class="room-field"><span>Width (m)</span><input id="room-width" type="number" min="1.5" max="20" step="0.1" inputmode="decimal"></label>
              <label class="room-field"><span>Depth (m)</span><input id="room-depth" type="number" min="1.5" max="20" step="0.1" inputmode="decimal"></label>
              <label class="room-field"><span>Height (m)</span><input id="room-height" type="number" min="1.5" max="6" step="0.1" inputmode="decimal"></label>
              <label class="room-field"><span>Temperature (C)</span><input id="room-temperature" type="number" min="0" max="40" step="0.5" inputmode="decimal"></label>
              <label class="room-field"><span>Listener facing (deg)</span><input id="room-facing" type="number" min="0" max="359" step="1" inputmode="decimal"></label>
              <label class="room-field"><span>Reflection order</span><select id="room-reflection-order">
                <option value="0">0 (direct only)</option>
                <option value="1">1</option>
                <option value="2">2</option>
                <option value="3">3</option>
                <option value="4">4</option>
                <option value="5">5</option>
                <option value="6">6</option>
              </select></label>
              <label class="room-field"><span>Max reflection time (ms)</span><input id="room-max-time" type="number" min="20" max="1000" step="10" inputmode="decimal"></label>
            </div>
            <div class="room-field-grid">
              <label class="room-field"><span>Wall material</span><select id="room-wall-material"></select></label>
              <label class="room-field"><span>Floor material</span><select id="room-floor-material"></select></label>
              <label class="room-field"><span>Ceiling material</span><select id="room-ceiling-material"></select></label>
            </div>
            <div class="room-canvas-wrap">
              <canvas id="room-topdown" class="room-canvas room-topdown" tabindex="0" role="img" aria-label="Top-down room plan with two speakers and listener. Drag room edges or corners to resize, and drag speakers or listener to move them."></canvas>
            </div>
            <div class="room-view3d-block">
              <div class="room-view3d-header">
                <span class="room-hint">3D view: drag background to orbit, wheel to zoom, Shift+drag to rotate room, Ctrl+drag to roll; drag W/D/H handles to resize</span>
                <span class="room-coord" id="room-view3d-status">View --</span>
                <button id="room-view3d-reset" class="room-button" type="button">Reset 3D view</button>
              </div>
              <div class="room-canvas-wrap">
                <canvas id="room-view3d" class="room-canvas room-view3d" tabindex="0" role="img" aria-label="3D perspective view of the room with width, depth and height drag handles and a view frustum"></canvas>
              </div>
              <div class="room-field-grid room-orient-grid">
                <label class="room-field"><span>Room yaw (deg, view-only)</span><input id="room-orient-yaw" type="number" min="0" max="359" step="1" inputmode="decimal"></label>
                <label class="room-field"><span>Room pitch (deg, view-only)</span><input id="room-orient-pitch" type="number" min="0" max="359" step="1" inputmode="decimal"></label>
                <label class="room-field"><span>Room roll (deg, view-only)</span><input id="room-orient-roll" type="number" min="0" max="359" step="1" inputmode="decimal"></label>
              </div>
            </div>
            <div class="room-coord-row">
              <span class="room-coord" id="room-listener-readout">Listener: --</span>
            </div>
            <div class="room-speaker-grid">
              <fieldset class="room-speaker-card room-speaker-a">
                <legend>Speaker A</legend>
                <label class="room-field"><span>Gain (dB)</span><input id="room-speaker-a-gain" type="number" min="-24" max="24" step="0.5" inputmode="decimal"></label>
                <label class="room-field"><span>Polarity</span><select id="room-speaker-a-polarity">
                  <option value="1">Normal</option>
                  <option value="-1">Invert</option>
                </select></label>
                <div class="room-coord" id="room-speaker-a-coords">x -- m, y -- m</div>
              </fieldset>
              <fieldset class="room-speaker-card room-speaker-b">
                <legend>Speaker B</legend>
                <label class="room-field"><span>Gain (dB)</span><input id="room-speaker-b-gain" type="number" min="-24" max="24" step="0.5" inputmode="decimal"></label>
                <label class="room-field"><span>Polarity</span><select id="room-speaker-b-polarity">
                  <option value="1">Normal</option>
                  <option value="-1">Invert</option>
                </select></label>
                <div class="room-coord" id="room-speaker-b-coords">x -- m, y -- m</div>
              </fieldset>
            </div>
          </section>

          <section class="room-panel room-panel-analysis" aria-labelledby="room-analysis-title">
            <div class="room-panel-header">
              <h3 id="room-analysis-title">Physics and early reflections</h3>
              <span class="room-hint">Approximate ear model, not a measured HRTF; light base resonance plus directional front/back pinna cue per path</span>
            </div>
            <div class="room-readout-grid">
              <div class="room-readout"><span>Speed of sound</span><strong id="room-readout-speed">--</strong></div>
              <div class="room-readout"><span>Head width</span><strong id="room-readout-head">--</strong></div>
              <div class="room-readout"><span>Ear-to-ear span</span><strong id="room-readout-earspan">--</strong></div>
              <div class="room-readout"><span>Ear canal quarter-wave</span><strong id="room-readout-quarter">--</strong></div>
              <div class="room-readout"><span>Ear resonance model peak</span><strong id="room-readout-earpeak">--</strong></div>
              <div class="room-readout"><span>Room volume</span><strong id="room-readout-volume">--</strong></div>
              <div class="room-readout"><span>Surface area</span><strong id="room-readout-surface">--</strong></div>
              <div class="room-readout"><span>Mean free path</span><strong id="room-readout-mfp">--</strong></div>
            </div>
            <div class="room-chart-grid">
              <canvas id="room-chart-ear" class="room-canvas room-chart" role="img" aria-label="Ear resonance gain versus frequency"></canvas>
              <canvas id="room-chart-decay" class="room-canvas room-chart" role="img" aria-label="RT60 and reflections to minus 60 dB by band"></canvas>
              <canvas id="room-chart-order" class="room-canvas room-chart" role="img" aria-label="Reflection paths by reflection order"></canvas>
            </div>
            <div class="room-section">
              <h4>Reflection summary</h4>
              <div id="room-reflection-summary" class="room-summary"></div>
            </div>
            <div class="room-section">
              <h4>Bands</h4>
              <div class="room-table-wrap">
                <table class="room-table">
                  <thead>
                    <tr>
                      <th scope="col">Hz</th>
                      <th scope="col">Absorption</th>
                      <th scope="col">Reflection</th>
                      <th scope="col">RT60 (s)</th>
                      <th scope="col">Decay (dB/s)</th>
                      <th scope="col">Refl. to -60 dB</th>
                    </tr>
                  </thead>
                  <tbody id="room-band-table"></tbody>
                </table>
              </div>
            </div>
          </section>

          <section class="room-panel room-panel-audio" aria-labelledby="room-audio-title">
            <div class="room-panel-header">
              <h3 id="room-audio-title">BRIR simulation and Equalizer APO output</h3>
              <span class="room-hint" id="room-audio-status">Idle</span>
            </div>
            <div class="room-audio-controls">
              <button id="room-compute" class="room-button room-button-primary" type="button">Compute response</button>
              <label class="room-field room-inline-field"><span>Test stimulus</span><select id="room-stimulus">
                <option value="click">Click</option>
                <option value="noise">Noise burst</option>
                <option value="sweep">Log sweep</option>
              </select></label>
              <button id="room-play" class="room-button" type="button">Play</button>
              <button id="room-stop" class="room-button" type="button" disabled>Stop</button>
              <button id="room-download" class="room-button" type="button">Download BRIR WAV</button>
            </div>
            <div class="room-readout-grid">
              <div class="room-readout"><span>IR length</span><strong id="room-sim-length">Not computed</strong></div>
              <div class="room-readout"><span>Peak level</span><strong id="room-sim-peak">--</strong></div>
              <div class="room-readout"><span>Peak time L / R</span><strong id="room-sim-peak-time">--</strong></div>
              <div class="room-readout"><span>Virtual channels</span><strong id="room-sim-channels">--</strong></div>
              <div class="room-readout"><span>Early paths per ear</span><strong id="room-sim-paths">--</strong></div>
              <div class="room-readout"><span>Early reflection info</span><strong id="room-sim-early">--</strong></div>
            </div>
            <div class="room-config-block">
              <div class="room-config-header">
                <h4>Equalizer APO room circuit (BRIR convolution)</h4>
                <button id="room-copy-config" class="room-button" type="button">Copy</button>
              </div>
              <div class="room-apply-row">
                <label class="room-field room-inline-field room-apply-field">
                  <input id="room-apply-toggle" type="checkbox">
                  <span>Apply room circuit to all Equalizer APO audio devices</span>
                </label>
                <span id="room-apply-status" class="room-apply-status" role="status" aria-live="polite">Not applied</span>
                <span class="room-hint room-apply-hint">4-channel per-speaker BRIR convolution (early reflections plus frequency-dependent RT60 echo tail), built for 44.1/48/96/192 kHz devices. BRIR WAVs are written beside the active Studio config for Equalizer APO's audio service; Studio bypass mutes it.</span>
              </div>
              <textarea id="room-apo-config" class="room-apo-config" readonly spellcheck="false" aria-label="Generated Equalizer APO room circuit configuration"></textarea>
            </div>
          </section>
        </div>
      </div>
    </div>
  `;
}

/**
 * Initialise the room simulator modal once and bind an optional trigger.
 * Returns a small controller API; repeated calls reuse the same modal.
 */
export function initRoomSimulator({ trigger } = {}) {
  if (typeof document === 'undefined') return null;
  if (controller) {
    if (trigger) controller.attachTrigger(trigger);
    return controller.api;
  }

  const overlay = document.createElement('div');
  overlay.id = MODAL_ID;
  overlay.className = 'room-overlay';
  overlay.hidden = true;
  overlay.setAttribute('role', 'dialog');
  overlay.setAttribute('aria-modal', 'true');
  overlay.setAttribute('aria-labelledby', 'room-title');
  overlay.innerHTML = markup();
  const host = document.body || document.documentElement;
  host.appendChild(overlay);

  const byId = (id) => overlay.querySelector(`#${id}`);
  const refs = {
    overlay,
    dialog: overlay.querySelector('.room-dialog'),
    close: byId('room-close'),
    saveStatus: byId('room-save-status'),
    width: byId('room-width'),
    depth: byId('room-depth'),
    height: byId('room-height'),
    temperature: byId('room-temperature'),
    facing: byId('room-facing'),
    reflectionOrder: byId('room-reflection-order'),
    maxTime: byId('room-max-time'),
    wallMaterial: byId('room-wall-material'),
    floorMaterial: byId('room-floor-material'),
    ceilingMaterial: byId('room-ceiling-material'),
    topdown: byId('room-topdown'),
    view3d: byId('room-view3d'),
    view3dStatus: byId('room-view3d-status'),
    view3dReset: byId('room-view3d-reset'),
    orientYaw: byId('room-orient-yaw'),
    orientPitch: byId('room-orient-pitch'),
    orientRoll: byId('room-orient-roll'),
    listenerReadout: byId('room-listener-readout'),
    speakerGain: [byId('room-speaker-a-gain'), byId('room-speaker-b-gain')],
    speakerPolarity: [byId('room-speaker-a-polarity'), byId('room-speaker-b-polarity')],
    speakerCoords: [byId('room-speaker-a-coords'), byId('room-speaker-b-coords')],
    readoutSpeed: byId('room-readout-speed'),
    readoutHead: byId('room-readout-head'),
    readoutEarspan: byId('room-readout-earspan'),
    readoutQuarter: byId('room-readout-quarter'),
    readoutEarpeak: byId('room-readout-earpeak'),
    readoutVolume: byId('room-readout-volume'),
    readoutSurface: byId('room-readout-surface'),
    readoutMfp: byId('room-readout-mfp'),
    chartEar: byId('room-chart-ear'),
    chartDecay: byId('room-chart-decay'),
    chartOrder: byId('room-chart-order'),
    reflectionSummary: byId('room-reflection-summary'),
    bandTable: byId('room-band-table'),
    bandCells: [],
    audioStatus: byId('room-audio-status'),
    compute: byId('room-compute'),
    stimulus: byId('room-stimulus'),
    play: byId('room-play'),
    stop: byId('room-stop'),
    download: byId('room-download'),
    simLength: byId('room-sim-length'),
    simPeak: byId('room-sim-peak'),
    simPeakTime: byId('room-sim-peak-time'),
    simChannels: byId('room-sim-channels'),
    simPaths: byId('room-sim-paths'),
    simEarly: byId('room-sim-early'),
    copyConfig: byId('room-copy-config'),
    applyToggle: byId('room-apply-toggle'),
    applyStatus: byId('room-apply-status'),
    apoConfig: byId('room-apo-config')
  };

  for (const select of [refs.wallMaterial, refs.floorMaterial, refs.ceilingMaterial]) {
    for (const material of Object.values(MATERIALS)) {
      const option = document.createElement('option');
      option.value = material.id;
      option.textContent = material.label;
      select.appendChild(option);
    }
  }

  let open = false;
  let room = normalizeRoomState({});
  let view3d = normalizeView3DState(DEFAULT_VIEW3D_STATE);
  let revision = 0;
  let dirty = false;
  let saveTimer = null;
  let saving = false;
  let lastFocused = null;
  let dragState = null;
  let dragPending = null;
  let dragFrame = null;
  let configPreviewPending = false;
  let canvasFrame = null;
  let playState = null;
  let synthCache = null;
  let copyTimer = null;
  let roomApplied = false;
  let applyBusy = false;
  let applyMessage = 'Not applied';
  let configPreviewRequest = 0;
  let configPreviewTimer = null;
  let metrics = null;
  let earCurve = null;
  let reflectionSummary = null;
  const boundTriggers = new WeakSet();

  function setText(element, text) {
    if (element) element.textContent = text;
  }

  function setSaveStatus(text, state, title = '') {
    if (!refs.saveStatus) return;
    refs.saveStatus.textContent = text;
    refs.saveStatus.dataset.state = state;
    refs.saveStatus.title = title;
  }

  function setAudioStatus(text) {
    setText(refs.audioStatus, text);
  }

  function syncApplyUi(message) {
    if (typeof message === 'string') applyMessage = message;
    if (refs.applyToggle) {
      refs.applyToggle.checked = roomApplied;
      refs.applyToggle.disabled = applyBusy;
    }
    setText(refs.applyStatus, applyMessage);
  }

  function recomputeDerived() {
    metrics = computeRoomMetrics(room);
    earCurve = earResonanceCurve(96, room.temperatureC);
    reflectionSummary = computeReflectionSummary(room);
  }

  function syncControls() {
    refs.width.value = formatInputNumber(room.width);
    refs.depth.value = formatInputNumber(room.depth);
    refs.height.value = formatInputNumber(room.height);
    refs.temperature.value = formatInputNumber(room.temperatureC);
    refs.facing.value = formatInputNumber(room.listener.facingDeg);
    refs.reflectionOrder.value = String(room.reflectionOrder);
    refs.maxTime.value = formatInputNumber(room.maxReflectionTimeMs);
    refs.wallMaterial.value = room.wallMaterial;
    refs.floorMaterial.value = room.floorMaterial;
    refs.ceilingMaterial.value = room.ceilingMaterial;
    for (let index = 0; index < 2; index += 1) {
      const speaker = room.speakers[index];
      refs.speakerGain[index].value = formatInputNumber(speaker.gainDb);
      refs.speakerPolarity[index].value = String(speaker.polarity === -1 ? -1 : 1);
    }
    syncView3DControls();
  }

  function syncView3DControls() {
    if (refs.orientYaw) refs.orientYaw.value = formatInputNumber(view3d.roomYawDeg);
    if (refs.orientPitch) refs.orientPitch.value = formatInputNumber(view3d.roomPitchDeg);
    if (refs.orientRoll) refs.orientRoll.value = formatInputNumber(view3d.roomRollDeg);
    if (refs.view3dStatus) {
      refs.view3dStatus.textContent = `View ${Math.round(view3d.cameraYawDeg)} deg / ${Math.round(view3d.cameraPitchDeg)} deg, zoom ${view3d.zoom.toFixed(2)}x`;
    }
  }

  function updateReadouts() {
    setText(refs.readoutSpeed, `${fixed(metrics.soundSpeed, 1)} m/s`);
    setText(refs.readoutHead, `${fixed(metrics.headWidthM, 3)} m`);
    setText(refs.readoutEarspan, `${fixed(metrics.earToEarM, 3)} m`);
    setText(refs.readoutQuarter, formatHz(earCurve && earCurve.quarterWaveHz));
    let peakHz = 0;
    let peakGain = -Infinity;
    if (earCurve && Array.isArray(earCurve.gainDb) && Array.isArray(earCurve.frequencies)) {
      const count = Math.min(earCurve.gainDb.length, earCurve.frequencies.length);
      for (let index = 0; index < count; index += 1) {
        const gain = finiteOr(earCurve.gainDb[index], -Infinity);
        if (gain > peakGain) {
          peakGain = gain;
          peakHz = finiteOr(earCurve.frequencies[index], 0);
        }
      }
    }
    if (Number.isFinite(peakGain) && peakHz > 0) {
      setText(refs.readoutEarpeak, `${formatHz(peakHz)} (${peakGain >= 0 ? '+' : ''}${peakGain.toFixed(1)} dB)`);
    } else {
      setText(refs.readoutEarpeak, '--');
    }
    setText(refs.readoutVolume, `${fixed(metrics.volumeM3, 2)} m^3`);
    setText(refs.readoutSurface, `${fixed(metrics.surfaceAreaM2, 2)} m^2`);
    setText(refs.readoutMfp, `${fixed(metrics.meanFreePathM, 3)} m`);
    setText(
      refs.listenerReadout,
      `Listener: x ${fixed(room.listener.x, 2)} m, y ${fixed(room.listener.y, 2)} m, facing ${fixed(room.listener.facingDeg, 1)} deg`
    );
    for (let index = 0; index < 2; index += 1) {
      const speaker = room.speakers[index];
      setText(
        refs.speakerCoords[index],
        `x ${fixed(speaker.x, 2)} m, y ${fixed(speaker.y, 2)} m, gain ${fixed(speaker.gainDb, 1)} dB, ${speaker.polarity === -1 ? 'inverted' : 'normal'}`
      );
    }
  }

  function buildBandTable() {
    refs.bandTable.textContent = '';
    refs.bandCells = [];
    for (const band of metrics.bands) {
      const row = document.createElement('tr');
      const cells = [];
      for (let column = 0; column < 6; column += 1) {
        const cell = document.createElement(column === 0 ? 'th' : 'td');
        if (column === 0) cell.scope = 'row';
        row.appendChild(cell);
        cells.push(cell);
      }
      cells[0].textContent = String(band.frequencyHz);
      refs.bandTable.appendChild(row);
      refs.bandCells.push(cells);
    }
  }

  function updateBandTable() {
    if (!metrics) return;
    if (refs.bandCells.length !== metrics.bands.length) buildBandTable();
    for (let index = 0; index < metrics.bands.length; index += 1) {
      const band = metrics.bands[index];
      const cells = refs.bandCells[index];
      if (!cells) continue;
      cells[0].textContent = String(band.frequencyHz);
      cells[1].textContent = fixed(band.absorption, 3);
      cells[2].textContent = fixed(band.reflectionCoefficient, 3);
      cells[3].textContent = fixed(band.rt60Sabine, 2);
      cells[3].title = `Sabine ${fixed(band.rt60Sabine, 2)} s, Eyring ${fixed(band.rt60Eyring, 2)} s`;
      cells[4].textContent = fixed(band.decayDbPerSec, 1);
      cells[5].textContent = fixed(band.reflectionsBefore60Db, 0);
    }
  }

  function updateReflectionSummary() {
    refs.reflectionSummary.textContent = '';
    if (!reflectionSummary) return;
    const fragment = document.createDocumentFragment();
    const addLine = (text) => {
      const line = document.createElement('div');
      line.className = 'room-summary-line';
      line.textContent = text;
      fragment.appendChild(line);
    };
    addLine(
      `Paths ${reflectionSummary.totalPaths} | reflections ${reflectionSummary.totalReflections} | `
      + `reflection rate ${fixed(metrics.reflectionRatePerSec, 0)}/s`
    );
    const chips = document.createElement('div');
    chips.className = 'room-summary-chips';
    for (const entry of reflectionSummary.byOrder) {
      const chip = document.createElement('span');
      chip.className = 'room-chip';
      chip.textContent = `Order ${entry.order}: ${entry.count}`;
      chips.appendChild(chip);
    }
    fragment.appendChild(chips);
    for (const speaker of reflectionSummary.speakers) {
      const label = speaker.index === 0 ? 'A' : 'B';
      const nearest = speaker.nearestReflectionMs === null
        ? 'none'
        : `${fixed(speaker.nearestReflectionMs, 1)} ms`;
      addLine(
        `${label}: direct ${fixed(speaker.directDistanceM, 2)} m / ${fixed(speaker.directDelayMs, 1)} ms | `
        + `nearest reflection ${nearest} | ${speaker.pathCount} paths (${speaker.reflectionCount} refl.)`
      );
    }
    addLine(
      `Left ear: ${reflectionSummary.ears.left.pathCount} paths (${reflectionSummary.ears.left.reflectionCount} refl.) | `
      + `Right ear: ${reflectionSummary.ears.right.pathCount} paths (${reflectionSummary.ears.right.reflectionCount} refl.)`
    );
    refs.reflectionSummary.appendChild(fragment);
  }

  function updateConfigPreview() {
    if (!refs.apoConfig) return;
    if (dragState) {
      configPreviewPending = true;
      return;
    }
    configPreviewPending = false;
    const requestId = ++configPreviewRequest;
    clearTimeout(configPreviewTimer);
    configPreviewTimer = setTimeout(() => {
      configPreviewTimer = null;
      void (async () => {
        try {
          if (typeof fetch !== 'function') throw new Error('Fetch unavailable');
          const response = await fetch('/api/room/snippet', { cache: 'no-store' });
          if (!response || !response.ok) throw new Error(`HTTP ${response ? response.status : 'error'}`);
          const config = await response.text();
          if (requestId !== configPreviewRequest || !refs.apoConfig) return;
          const scrollTop = refs.apoConfig.scrollTop;
          refs.apoConfig.value = config;
          refs.apoConfig.scrollTop = scrollTop;
        } catch (error) {
          if (requestId !== configPreviewRequest || !refs.apoConfig) return;
          refs.apoConfig.value = `Configuration preview failed: ${error && error.message ? error.message : 'unknown error'}`;
        }
      })();
    }, 60);
  }

  function updateSimDisplay() {
    const key = roomKey(room);
    const synth = synthCache && synthCache.roomKey === key ? synthCache.synth : null;
    if (!synth) {
      setText(refs.simLength, 'Not computed');
      setText(refs.simPeak, '--');
      setText(refs.simPeakTime, '--');
      setText(refs.simChannels, '--');
      setText(refs.simPaths, '--');
      if (reflectionSummary) {
        const a = reflectionSummary.speakers[0] ? reflectionSummary.speakers[0].nearestReflectionMs : null;
        const b = reflectionSummary.speakers[1] ? reflectionSummary.speakers[1].nearestReflectionMs : null;
        setText(
          refs.simEarly,
          `Nearest refl. A ${a === null ? 'none' : `${fixed(a, 1)} ms`} / B ${b === null ? 'none' : `${fixed(b, 1)} ms`} | run to synthesise`
        );
      } else {
        setText(refs.simEarly, '--');
      }
      return;
    }
    const peakDb = synth.peakAbs > 0 ? 20 * Math.log10(synth.peakAbs) : -Infinity;
    setText(
      refs.simLength,
      `${fixed(synth.durationSec, 2)} s (${synth.lengthSamples} samples @ ${synth.sampleRate} Hz)`
    );
    setText(
      refs.simPeak,
      `${fixed(synth.peakAbs, 3)}${Number.isFinite(peakDb) ? ` (${fixed(peakDb, 1)} dBFS)` : ''}`
    );
    setText(
      refs.simPeakTime,
      `${fixed(synth.peakTimeMsLeft, 1)} ms / ${fixed(synth.peakTimeMsRight, 1)} ms`
    );
    setText(refs.simChannels, `${synth.virtualChannels}`);
    setText(refs.simPaths, `${synth.earlyPathCount}`);
    const a = reflectionSummary && reflectionSummary.speakers[0] ? reflectionSummary.speakers[0].nearestReflectionMs : null;
    const b = reflectionSummary && reflectionSummary.speakers[1] ? reflectionSummary.speakers[1].nearestReflectionMs : null;
    const totalReflections = reflectionSummary ? reflectionSummary.totalReflections : 0;
    setText(
      refs.simEarly,
      `Nearest refl. A ${a === null ? 'none' : `${fixed(a, 1)} ms`} / B ${b === null ? 'none' : `${fixed(b, 1)} ms`} | ${totalReflections} reflections`
    );
  }

  function syncSimulationUi() {
    if (!refs) return;
    if (refs.play) refs.play.disabled = Boolean(playState);
    if (refs.stop) refs.stop.disabled = !playState;
  }

  function renderTopDown() {
    if (!open) return;
    const prepared = prepareCanvas(refs.topdown, TOPDOWN_FALLBACK.width, TOPDOWN_FALLBACK.height);
    if (!prepared) return;
    const stage = dragState && dragState.type === 'room-resize' ? dragState.currentStage : null;
    drawRoomTopDown(prepared.ctx, prepared.width, prepared.height, room, null, stage ? { fixedStage: stage } : {});
  }

  function renderView3D() {
    if (!open) return;
    const prepared = prepareCanvas(refs.view3d, VIEW3D_FALLBACK.width, VIEW3D_FALLBACK.height);
    if (!prepared) return;
    drawRoomView3D(prepared.ctx, prepared.width, prepared.height, room, view3d);
  }

  function renderCharts() {
    if (!open) return;
    if (!metrics || !earCurve || !reflectionSummary) recomputeDerived();
    const ear = prepareCanvas(refs.chartEar, CHART_FALLBACK.width, CHART_FALLBACK.height);
    if (ear) drawEarResonanceChart(ear.ctx, ear.width, ear.height, earCurve);
    const decay = prepareCanvas(refs.chartDecay, CHART_FALLBACK.width, CHART_FALLBACK.height);
    if (decay) drawDecayChart(decay.ctx, decay.width, decay.height, metrics);
    const order = prepareCanvas(refs.chartOrder, CHART_FALLBACK.width, CHART_FALLBACK.height);
    if (order) drawReflectionOrderChart(order.ctx, order.width, order.height, reflectionSummary);
  }

  function renderCanvases() {
    if (!open) return;
    renderTopDown();
    renderView3D();
    renderCharts();
  }

  function updateAllOutputs() {
    updateReadouts();
    updateBandTable();
    updateReflectionSummary();
    updateConfigPreview();
    updateSimDisplay();
    syncSimulationUi();
    if (open) renderCanvases();
  }

  function scheduleCanvasRender() {
    if (canvasFrame !== null) return;
    const raf = typeof requestAnimationFrame === 'function'
      ? requestAnimationFrame
      : (callback) => setTimeout(callback, 16);
    canvasFrame = raf(() => {
      canvasFrame = null;
      if (open) renderCanvases();
    });
  }

  async function loadRoomState() {
    const startedRevision = revision;
    try {
      if (typeof fetch !== 'function') throw new Error('Fetch unavailable');
      const response = await fetch(SAVE_ENDPOINT, { cache: 'no-store' });
      if (!response || !response.ok) throw new Error(`HTTP ${response ? response.status : 'error'}`);
      let payload = null;
      if (typeof response.json === 'function') {
        try {
          payload = await response.json();
        } catch {
          payload = null;
        }
      }
      if (revision !== startedRevision || dirty || saving || saveTimer !== null) return;
      const loaded = normalizeRoomState(payload && payload.room);
      const changed = roomKey(loaded) !== roomKey(room);
      room = loaded;
      if (!applyBusy && payload && typeof payload.applied === 'boolean') {
        roomApplied = payload.applied;
        applyMessage = roomApplied ? 'Applied to all Equalizer APO devices' : 'Not applied';
      }
      syncControls();
      syncApplyUi();
      if (changed || open) {
        recomputeDerived();
        updateAllOutputs();
      }
      setSaveStatus('Loaded', 'saved');
    } catch (error) {
      if (revision !== startedRevision) return;
      setSaveStatus('Load failed', 'error', error && error.message ? error.message : 'Room state request failed');
    }
  }

  async function flushSave() {
    if (saving) {
      if (saveTimer === null) {
        saveTimer = setTimeout(() => {
          saveTimer = null;
          void flushSave();
        }, 150);
      }
      return;
    }
    const sentRevision = revision;
    const snapshot = normalizeRoomState(room);
    saving = true;
    setSaveStatus('Saving...', 'saving');
    try {
      if (typeof fetch !== 'function') throw new Error('Fetch unavailable');
      const response = await fetch(SAVE_ENDPOINT, {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(snapshot),
        cache: 'no-store'
      });
      if (!response || !response.ok) throw new Error(`HTTP ${response ? response.status : 'error'}`);
      if (typeof response.json === 'function') {
        try {
          await response.json();
        } catch {
          // Response body is optional for persistence confirmation.
        }
      }
      if (sentRevision === revision && saveTimer === null) {
        dirty = false;
        setSaveStatus('Saved', 'saved');
      }
    } catch (error) {
      dirty = true;
      setSaveStatus('Save failed', 'error', error && error.message ? error.message : 'Room state request failed');
    } finally {
      saving = false;
    }
  }

  function queueSave() {
    dirty = true;
    clearTimeout(saveTimer);
    saveTimer = setTimeout(() => {
      saveTimer = null;
      void flushSave();
    }, SAVE_DEBOUNCE_MS);
    setSaveStatus('Saving...', 'saving');
  }

  function applyRoom(nextInput, { syncInputs = false, persist = true, resetSources = false } = {}) {
    let next = normalizeRoomState(nextInput);
    const resized = resetSources || next.width !== room.width || next.depth !== room.depth || next.height !== room.height;
    if (resized) {
      // A room resize restores the default source layout: listener centred in
      // the room, speakers symmetric in front and equidistant from the listener.
      const placement = defaultRoomPositions(next.width, next.depth);
      next = normalizeRoomState({
        ...next,
        listener: { ...next.listener, x: placement.listener.x, y: placement.listener.y },
        speakers: next.speakers.map((speaker, index) => ({
          ...speaker,
          x: placement.speakers[index].x,
          y: placement.speakers[index].y
        }))
      });
    }
    const changed = roomKey(next) !== roomKey(room);
    room = next;
    if (syncInputs) syncControls();
    if (!changed) return;
    if (persist) {
      revision += 1;
      queueSave();
    }
    recomputeDerived();
    updateAllOutputs();
  }

  function updateSpeaker(index, patch, commit) {
    if (index < 0 || index > 1) return;
    const speakers = room.speakers.map((speaker, speakerIndex) => (
      speakerIndex === index ? { ...speaker, ...patch } : speaker
    ));
    applyRoom({ ...room, speakers }, { syncInputs: commit });
  }

  function applyView3D(nextInput, { syncInputs = false } = {}) {
    const next = normalizeView3DState(nextInput);
    const changed = next.cameraYawDeg !== view3d.cameraYawDeg
      || next.cameraPitchDeg !== view3d.cameraPitchDeg
      || next.zoom !== view3d.zoom
      || next.roomYawDeg !== view3d.roomYawDeg
      || next.roomPitchDeg !== view3d.roomPitchDeg
      || next.roomRollDeg !== view3d.roomRollDeg;
    view3d = next;
    if (syncInputs) syncView3DControls();
    else if (refs.view3dStatus) {
      refs.view3dStatus.textContent = `View ${Math.round(view3d.cameraYawDeg)} deg / ${Math.round(view3d.cameraPitchDeg)} deg, zoom ${view3d.zoom.toFixed(2)}x`;
    }
    if (changed && open) renderView3D();
  }

  function flushDragPending() {
    if (!dragPending) return;
    const pending = dragPending;
    dragPending = null;
    if (pending.type === 'room') {
      applyRoom(pending.room, { syncInputs: true, resetSources: Boolean(pending.resetSources) });
    } else if (pending.type === 'view3d') {
      applyView3D(pending.view, { syncInputs: true });
    } else if (pending.type === 'listener') {
      if (room.listener.x === pending.x && room.listener.y === pending.y) return;
      applyRoom({
        ...room,
        listener: { ...room.listener, x: pending.x, y: pending.y }
      }, { syncInputs: false });
    } else if (pending.type === 'speaker' && pending.index >= 0 && pending.index < 2) {
      const speaker = room.speakers[pending.index];
      if (!speaker || (speaker.x === pending.x && speaker.y === pending.y)) return;
      updateSpeaker(pending.index, { x: pending.x, y: pending.y }, false);
    }
  }

  function scheduleDragFlush() {
    if (dragFrame !== null) return;
    const raf = typeof requestAnimationFrame === 'function'
      ? requestAnimationFrame
      : (callback) => setTimeout(callback, 16);
    dragFrame = raf(() => {
      dragFrame = null;
      flushDragPending();
    });
  }

  function bindNumber(input, apply, { commitOnly = false } = {}) {
    if (!input) return;
    const handle = (event) => {
      const raw = input.value;
      if (raw.trim() === '') {
        if (event.type === 'change') syncControls();
        return;
      }
      const value = Number(raw);
      if (!Number.isFinite(value)) {
        if (event.type === 'change') syncControls();
        return;
      }
      apply(value, event.type === 'change');
    };
    if (commitOnly) {
      input.addEventListener('change', handle);
    } else {
      input.addEventListener('input', handle);
      input.addEventListener('change', handle);
    }
  }

  function bindEvents() {
    bindNumber(refs.width, (value, commit) => applyRoom({ ...room, width: value }, { syncInputs: commit }), { commitOnly: true });
    bindNumber(refs.depth, (value, commit) => applyRoom({ ...room, depth: value }, { syncInputs: commit }), { commitOnly: true });
    bindNumber(refs.height, (value, commit) => applyRoom({ ...room, height: value }, { syncInputs: commit }));
    bindNumber(refs.temperature, (value, commit) => applyRoom({ ...room, temperatureC: value }, { syncInputs: commit }));
    bindNumber(refs.maxTime, (value, commit) => applyRoom({ ...room, maxReflectionTimeMs: value }, { syncInputs: commit }));
    bindNumber(refs.facing, (value, commit) => applyRoom({
      ...room,
      listener: { ...room.listener, facingDeg: value }
    }, { syncInputs: commit }));
    bindNumber(refs.orientYaw, (value, commit) => applyView3D({ ...view3d, roomYawDeg: value }, { syncInputs: commit }));
    bindNumber(refs.orientPitch, (value, commit) => applyView3D({ ...view3d, roomPitchDeg: value }, { syncInputs: commit }));
    bindNumber(refs.orientRoll, (value, commit) => applyView3D({ ...view3d, roomRollDeg: value }, { syncInputs: commit }));
    for (let index = 0; index < 2; index += 1) {
      bindNumber(refs.speakerGain[index], (value, commit) => updateSpeaker(index, { gainDb: value }, commit));
    }

    const bindSelect = (select, handler) => {
      if (!select) return;
      select.addEventListener('change', handler);
      select.addEventListener('input', handler);
    };
    bindSelect(refs.reflectionOrder, () => {
      applyRoom({ ...room, reflectionOrder: Number(refs.reflectionOrder.value) }, { syncInputs: true });
    });
    bindSelect(refs.wallMaterial, () => {
      applyRoom({ ...room, wallMaterial: refs.wallMaterial.value }, { syncInputs: true });
    });
    bindSelect(refs.floorMaterial, () => {
      applyRoom({ ...room, floorMaterial: refs.floorMaterial.value }, { syncInputs: true });
    });
    bindSelect(refs.ceilingMaterial, () => {
      applyRoom({ ...room, ceilingMaterial: refs.ceilingMaterial.value }, { syncInputs: true });
    });
    for (let index = 0; index < 2; index += 1) {
      const select = refs.speakerPolarity[index];
      bindSelect(select, () => {
        const polarity = Number(select.value) === -1 ? -1 : 1;
        updateSpeaker(index, { polarity }, true);
      });
    }

    const canvas = refs.topdown;
    const topDownSize = () => measureCanvas(canvas, TOPDOWN_FALLBACK.width, TOPDOWN_FALLBACK.height);
    const updateTopDownHoverCursor = (event) => {
      if (dragState) return;
      const size = topDownSize();
      const hit = hitTestTopDown(
        event.clientX - size.left,
        event.clientY - size.top,
        size.width,
        size.height,
        room
      );
      if (hit && hit.type === 'room-resize') canvas.style.cursor = resizeCursorForEdges(hit.edges);
      else if (hit && (hit.type === 'speaker' || hit.type === 'listener')) canvas.style.cursor = 'grab';
      else canvas.style.cursor = '';
    };

    canvas.addEventListener('pointerdown', (event) => {
      if (event.button !== undefined && event.button !== 0) return;
      const size = topDownSize();
      const hit = hitTestTopDown(
        event.clientX - size.left,
        event.clientY - size.top,
        size.width,
        size.height,
        room
      );
      if (!hit || !hit.type) return;
      if (hit.type === 'room-resize') {
        const layout = createTopDownLayout(size.width, size.height, room);
        if (!(layout.scalePxPerM > 0) || !(layout.roomRect.w > 0) || !(layout.roomRect.h > 0)) return;
        dragState = {
          type: 'room-resize',
          pointerId: event.pointerId,
          edges: hit.edges.slice(),
          baseRoom: room,
          lastRoomKey: roomKey(room),
          startScale: layout.scalePxPerM,
          startRect: { ...layout.roomRect },
          currentStage: {
            scalePxPerM: layout.scalePxPerM,
            originX: layout.roomRect.x,
            originY: layout.roomRect.y
          }
        };
      } else {
        dragState = { type: hit.type, index: hit.index, pointerId: event.pointerId };
      }
      try {
        if (typeof canvas.setPointerCapture === 'function') canvas.setPointerCapture(event.pointerId);
      } catch {
        // Pointer capture is best-effort.
      }
      try {
        event.preventDefault();
      } catch {
        // Ignore non-cancelable synthetic events.
      }
    });

    canvas.addEventListener('pointermove', (event) => {
      if (!dragState || event.pointerId !== dragState.pointerId) {
        if (!dragState) updateTopDownHoverCursor(event);
        return;
      }
      const size = topDownSize();
      if (dragState.type === 'room-resize') {
        const rect = dragState.startRect;
        const scale = dragState.startScale;
        if (!(scale > 0) || !(rect.w > 0) || !(rect.h > 0)) return;
        const edges = dragState.edges;
        const px = event.clientX - size.left;
        const py = event.clientY - size.top;
        const anchorLeft = rect.x;
        const anchorRight = rect.x + rect.w;
        const anchorTop = rect.y;
        const anchorBottom = rect.y + rect.h;
        let width = dragState.baseRoom.width;
        let depth = dragState.baseRoom.depth;
        if (edges.includes('right')) width = (px - anchorLeft) / scale;
        else if (edges.includes('left')) width = (anchorRight - px) / scale;
        if (edges.includes('bottom')) depth = (py - anchorTop) / scale;
        else if (edges.includes('top')) depth = (anchorBottom - py) / scale;
        width = Math.min(MAX_ROOM_DIMENSION_M, Math.max(MIN_ROOM_DIMENSION_M, width));
        depth = Math.min(MAX_ROOM_DIMENSION_M, Math.max(MIN_ROOM_DIMENSION_M, depth));
        const originX = edges.includes('left') ? anchorRight - width * scale : anchorLeft;
        const originY = edges.includes('top') ? anchorBottom - depth * scale : anchorTop;
        dragState.currentStage = { scalePxPerM: scale, originX, originY };
        const nextRoom = normalizeRoomState({ ...dragState.baseRoom, width, depth });
        const nextKey = roomKey(nextRoom);
        if (nextKey === dragState.lastRoomKey) return;
        dragState.lastRoomKey = nextKey;
        dragPending = { type: 'room', room: nextRoom, resetSources: true };
        scheduleDragFlush();
        try {
          event.preventDefault();
        } catch {
          // Ignore non-cancelable synthetic events.
        }
        return;
      }
      const layout = createTopDownLayout(size.width, size.height, room);
      const position = layout.canvasToRoom(event.clientX - size.left, event.clientY - size.top);
      const x = roundToCm(position.x);
      const y = roundToCm(position.y);
      if (dragState.type === 'listener') {
        if (room.listener.x === x && room.listener.y === y) return;
        dragPending = { type: 'listener', x, y };
      } else if (dragState.type === 'speaker' && dragState.index >= 0 && dragState.index < 2) {
        const speaker = room.speakers[dragState.index];
        if (!speaker || (speaker.x === x && speaker.y === y)) return;
        dragPending = { type: 'speaker', index: dragState.index, x, y };
      } else {
        return;
      }
      scheduleDragFlush();
      try {
        event.preventDefault();
      } catch {
        // Ignore non-cancelable synthetic events.
      }
    });

    const endDrag = (event) => {
      if (!dragState) return;
      if (event && event.pointerId !== undefined && event.pointerId !== dragState.pointerId) return;
      const pointerId = dragState.pointerId;
      const wasRoomResize = dragState.type === 'room-resize';
      if (dragFrame !== null) {
        if (typeof cancelAnimationFrame === 'function') cancelAnimationFrame(dragFrame);
        dragFrame = null;
      }
      flushDragPending();
      dragState = null;
      if (wasRoomResize) {
        syncControls();
        renderTopDown();
      }
      if (configPreviewPending) updateConfigPreview();
      try {
        if (typeof canvas.releasePointerCapture === 'function' && (!canvas.hasPointerCapture || canvas.hasPointerCapture(pointerId))) {
          canvas.releasePointerCapture(pointerId);
        }
      } catch {
        // Pointer capture release is best-effort.
      }
    };
    canvas.addEventListener('pointerup', endDrag);
    canvas.addEventListener('pointercancel', endDrag);
    canvas.addEventListener('pointerleave', () => {
      if (!dragState) canvas.style.cursor = '';
    });

    const viewCanvas = refs.view3d;
    if (viewCanvas) {
      const viewSize = () => measureCanvas(viewCanvas, VIEW3D_FALLBACK.width, VIEW3D_FALLBACK.height);
      const updateViewHoverCursor = (event) => {
        if (dragState) return;
        const size = viewSize();
        const hit = hitTestRoom3D(
          event.clientX - size.left,
          event.clientY - size.top,
          size.width,
          size.height,
          room,
          view3d
        );
        viewCanvas.style.cursor = hit && hit.type === 'handle' ? 'pointer' : '';
      };
      viewCanvas.addEventListener('pointerdown', (event) => {
        if (event.button !== undefined && event.button !== 0) return;
        const size = viewSize();
        const hit = hitTestRoom3D(
          event.clientX - size.left,
          event.clientY - size.top,
          size.width,
          size.height,
          room,
          view3d
        );
        if (hit && hit.type === 'handle') {
          const dragVector = getDimensionDragVector3D(hit.axis, room, view3d, size.width, size.height);
          if (!(Math.hypot(dragVector.dx, dragVector.dy) > 0.5)) return;
          const baseValue = hit.axis === 'width' ? room.width : hit.axis === 'depth' ? room.depth : room.height;
          dragState = {
            type: 'view3d-axis',
            pointerId: event.pointerId,
            axis: hit.axis,
            baseRoom: room,
            baseValue,
            lastValue: baseValue,
            startX: event.clientX,
            startY: event.clientY,
            dragDx: dragVector.dx,
            dragDy: dragVector.dy
          };
        } else if (event.shiftKey) {
          dragState = {
            type: 'view3d-orient',
            pointerId: event.pointerId,
            startX: event.clientX,
            startY: event.clientY,
            baseView: { ...view3d }
          };
        } else if (event.ctrlKey || event.metaKey) {
          dragState = {
            type: 'view3d-roll',
            pointerId: event.pointerId,
            startX: event.clientX,
            startY: event.clientY,
            baseView: { ...view3d }
          };
        } else {
          dragState = {
            type: 'view3d-orbit',
            pointerId: event.pointerId,
            startX: event.clientX,
            startY: event.clientY,
            baseView: { ...view3d }
          };
        }
        try {
          if (typeof viewCanvas.setPointerCapture === 'function') viewCanvas.setPointerCapture(event.pointerId);
        } catch {
          // Pointer capture is best-effort.
        }
        try {
          event.preventDefault();
        } catch {
          // Ignore non-cancelable synthetic events.
        }
      });

      viewCanvas.addEventListener('pointermove', (event) => {
        if (!dragState || event.pointerId !== dragState.pointerId) {
          if (!dragState) updateViewHoverCursor(event);
          return;
        }
        if (!String(dragState.type).startsWith('view3d-')) return;
        if (dragState.type === 'view3d-axis') {
          const lenSq = dragState.dragDx * dragState.dragDx + dragState.dragDy * dragState.dragDy;
          if (!(lenSq > 1e-6)) return;
          const deltaMeters = (
            (event.clientX - dragState.startX) * dragState.dragDx
            + (event.clientY - dragState.startY) * dragState.dragDy
          ) / lenSq;
          const axis = dragState.axis;
          const base = dragState.baseRoom;
          const min = axis === 'height' ? MIN_ROOM_HEIGHT_M : MIN_ROOM_DIMENSION_M;
          const max = axis === 'height' ? MAX_ROOM_HEIGHT_M : MAX_ROOM_DIMENSION_M;
          const value = Math.min(max, Math.max(min, dragState.baseValue + deltaMeters));
          if (value === dragState.lastValue) return;
          dragState.lastValue = value;
          const nextRoom = normalizeRoomState({ ...base, [axis]: value });
          dragPending = { type: 'room', room: nextRoom, resetSources: true };
          scheduleDragFlush();
          try {
            event.preventDefault();
          } catch {
            // Ignore non-cancelable synthetic events.
          }
          return;
        }
        const dx = event.clientX - dragState.startX;
        const dy = event.clientY - dragState.startY;
        let nextView = dragState.baseView;
        if (dragState.type === 'view3d-orbit') {
          nextView = {
            ...dragState.baseView,
            cameraYawDeg: dragState.baseView.cameraYawDeg - dx * 0.45,
            cameraPitchDeg: dragState.baseView.cameraPitchDeg - dy * 0.35
          };
        } else if (dragState.type === 'view3d-orient') {
          nextView = {
            ...dragState.baseView,
            roomYawDeg: dragState.baseView.roomYawDeg + dx * 0.5,
            roomPitchDeg: dragState.baseView.roomPitchDeg + dy * 0.5
          };
        } else if (dragState.type === 'view3d-roll') {
          nextView = { ...dragState.baseView, roomRollDeg: dragState.baseView.roomRollDeg + dx * 0.5 };
        }
        dragPending = { type: 'view3d', view: normalizeView3DState(nextView) };
        scheduleDragFlush();
        try {
          event.preventDefault();
        } catch {
          // Ignore non-cancelable synthetic events.
        }
      });

      const endViewDrag = (event) => {
        if (!dragState || !String(dragState.type).startsWith('view3d-')) return;
        if (event && event.pointerId !== undefined && event.pointerId !== dragState.pointerId) return;
        const pointerId = dragState.pointerId;
        if (dragFrame !== null) {
          if (typeof cancelAnimationFrame === 'function') cancelAnimationFrame(dragFrame);
          dragFrame = null;
        }
        flushDragPending();
        dragState = null;
        viewCanvas.style.cursor = '';
        if (configPreviewPending) updateConfigPreview();
        try {
          if (typeof viewCanvas.releasePointerCapture === 'function'
            && (!viewCanvas.hasPointerCapture || viewCanvas.hasPointerCapture(pointerId))) {
            viewCanvas.releasePointerCapture(pointerId);
          }
        } catch {
          // Pointer capture release is best-effort.
        }
      };
      viewCanvas.addEventListener('pointerup', endViewDrag);
      viewCanvas.addEventListener('pointercancel', endViewDrag);
      viewCanvas.addEventListener('pointerleave', () => {
        if (!dragState) viewCanvas.style.cursor = '';
      });
      viewCanvas.addEventListener('wheel', (event) => {
        const delta = Number(event.deltaY);
        if (!Number.isFinite(delta) || delta === 0) return;
        try {
          event.preventDefault();
        } catch {
          // Ignore non-cancelable synthetic events.
        }
        applyView3D({ ...view3d, zoom: view3d.zoom * Math.exp(-delta * 0.0012) }, { syncInputs: true });
      }, { passive: false });
    }

    refs.close.addEventListener('click', closeRoom);
    overlay.addEventListener('click', (event) => {
      if (event.target === overlay) closeRoom();
    });

    refs.compute.addEventListener('click', () => {
      ensureSynth();
    });
    refs.play.addEventListener('click', () => {
      handlePlay();
    });
    refs.stop.addEventListener('click', () => {
      stopAudio();
    });
    refs.download.addEventListener('click', () => {
      void handleDownload();
    });
    refs.copyConfig.addEventListener('click', () => {
      void handleCopyConfig();
    });
    if (refs.view3dReset) {
      refs.view3dReset.addEventListener('click', () => {
        applyView3D(DEFAULT_VIEW3D_STATE, { syncInputs: true });
      });
    }
    if (refs.applyToggle) {
      refs.applyToggle.addEventListener('change', () => {
        void handleApplyToggle();
      });
    }
  }

  function ensureSynth(sampleRate = 48000) {
    const snapshot = normalizeRoomState(room);
    const snapshotKey = roomKey(snapshot);
    if (synthCache && synthCache.roomKey === snapshotKey && synthCache.sampleRate === sampleRate) {
      updateSimDisplay();
      setAudioStatus('Response ready (cached)');
      return synthCache.synth;
    }
    let synth = null;
    try {
      setAudioStatus('Computing response...');
      synth = synthesizeRoomResponse(snapshot, { sampleRate });
      synthCache = { roomKey: snapshotKey, sampleRate, synth };
      setAudioStatus(`Ready: ${fixed(synth.durationSec, 2)} s, ${synth.virtualChannels} virtual channels`);
    } catch (error) {
      synth = null;
      setAudioStatus(`Simulation failed: ${error && error.message ? error.message : 'unknown error'}`);
    }
    updateSimDisplay();
    syncSimulationUi();
    return synth;
  }

  function closeContext(context) {
    if (!context) return;
    try {
      if (typeof context.close === 'function') {
        const result = context.close();
        if (result && typeof result.catch === 'function') result.catch(() => {});
      }
    } catch {
      // Context may already be closed.
    }
  }

  function stopAudio({ silent = false } = {}) {
    if (!playState) {
      if (!silent) syncSimulationUi();
      return;
    }
    const state = playState;
    playState = null;
    clearTimeout(state.timer);
    try {
      if (state.source) {
        state.source.onended = null;
        if (typeof state.source.stop === 'function') state.source.stop();
      }
    } catch {
      // Source may not have started or may already have ended.
    }
    for (const node of [state.source, state.convolver, state.gain]) {
      try {
        if (node && typeof node.disconnect === 'function') node.disconnect();
      } catch {
        // Disconnect is best-effort.
      }
    }
    closeContext(state.context);
    if (!silent) setAudioStatus('Stopped');
    syncSimulationUi();
  }

  function handlePlay() {
    if (playState) return;
    const AudioCtor = typeof window !== 'undefined' ? (window.AudioContext || window.webkitAudioContext) : null;
    if (!AudioCtor) {
      setAudioStatus('Web Audio API unavailable');
      return;
    }
    stopAudio({ silent: true });
    let context;
    try {
      context = new AudioCtor();
    } catch (error) {
      setAudioStatus(`Audio unavailable: ${error && error.message ? error.message : 'unknown error'}`);
      return;
    }
    if (context.state === 'suspended' && typeof context.resume === 'function') {
      try {
        const resumed = context.resume();
        if (resumed && typeof resumed.catch === 'function') resumed.catch(() => {});
      } catch {
        // Resume is best-effort; playback may still work.
      }
    }
    const synth = ensureSynth(context.sampleRate);
    if (!synth) {
      closeContext(context);
      syncSimulationUi();
      return;
    }
    if (!open) {
      closeContext(context);
      syncSimulationUi();
      return;
    }
    const kind = refs.stimulus.value;
    const playbackRate = context.sampleRate;
    let source = null;
    let convolver = null;
    let gainNode = null;
    let timer = null;
    try {
      const brirBuffer = context.createBuffer(2, synth.lengthSamples, playbackRate);
      if (typeof brirBuffer.copyToChannel === 'function') {
        brirBuffer.copyToChannel(synth.left, 0);
        brirBuffer.copyToChannel(synth.right, 1);
      } else {
        brirBuffer.getChannelData(0).set(synth.left);
        brirBuffer.getChannelData(1).set(synth.right);
      }
      const stimulus = renderTestStimulus(kind, playbackRate);
      const stimulusBuffer = context.createBuffer(1, Math.max(1, stimulus.length), playbackRate);
      if (typeof stimulusBuffer.copyToChannel === 'function') {
        stimulusBuffer.copyToChannel(stimulus, 0);
      } else {
        stimulusBuffer.getChannelData(0).set(stimulus);
      }
      source = context.createBufferSource();
      source.buffer = stimulusBuffer;
      convolver = context.createConvolver();
      convolver.normalize = false;
      convolver.buffer = brirBuffer;
      gainNode = context.createGain();
      gainNode.gain.value = PLAYBACK_GAIN;
      source.connect(convolver);
      convolver.connect(gainNode);
      gainNode.connect(context.destination);
      const durationMs = ((stimulus.length + synth.lengthSamples) / playbackRate) * 1000 + 150;
      timer = setTimeout(() => {
        stopAudio({ silent: true });
        setAudioStatus('Playback finished');
      }, durationMs);
      playState = { context, source, convolver, gain: gainNode, timer };
      source.start(0);
      setAudioStatus(`Playing ${kind} through BRIR`);
      syncSimulationUi();
    } catch (error) {
      clearTimeout(timer);
      for (const node of [source, convolver, gainNode]) {
        try {
          if (node && typeof node.disconnect === 'function') node.disconnect();
        } catch {
          // Disconnect is best-effort.
        }
      }
      closeContext(context);
      playState = null;
      setAudioStatus(`Playback failed: ${error && error.message ? error.message : 'unknown error'}`);
      syncSimulationUi();
    }
  }

  async function handleDownload() {
    try {
      const synth = ensureSynth();
      if (!synth) return;
      if (typeof Blob === 'undefined' || typeof URL === 'undefined' || typeof URL.createObjectURL !== 'function') {
        throw new Error('Blob download unavailable');
      }
      const bytes = encodeStereoFloat32Wav(synth.left, synth.right, synth.sampleRate);
      const blob = new Blob([bytes], { type: 'audio/wav' });
      const url = URL.createObjectURL(blob);
      const link = document.createElement('a');
      link.href = url;
      link.download = `room-brir-${fixed(room.width, 1)}x${fixed(room.depth, 1)}x${fixed(room.height, 1)}.wav`;
      link.style.display = 'none';
      document.body.appendChild(link);
      link.click();
      link.remove();
      setTimeout(() => {
        try {
          URL.revokeObjectURL(url);
        } catch {
          // Revoke is best-effort.
        }
      }, 5000);
      setAudioStatus('BRIR WAV downloaded');
    } catch (error) {
      setAudioStatus(`Download failed: ${error && error.message ? error.message : 'unknown error'}`);
    }
  }

  async function handleApplyToggle() {
    if (!refs.applyToggle || applyBusy) return;
    const desired = refs.applyToggle.checked;
    const previous = roomApplied;
    roomApplied = desired;
    applyBusy = true;
    syncApplyUi('Applying to Equalizer APO...');
    try {
      if (typeof fetch !== 'function') throw new Error('Fetch unavailable');
      const response = await fetch('/api/room/apply', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ applied: desired }),
        cache: 'no-store'
      });
      if (!response || !response.ok) throw new Error(`HTTP ${response ? response.status : 'error'}`);
      let payload = null;
      if (typeof response.json === 'function') {
        try {
          payload = await response.json();
        } catch {
          payload = null;
        }
      }
      roomApplied = payload && typeof payload.applied === 'boolean' ? payload.applied : desired;
      applyMessage = roomApplied ? 'Applied to all Equalizer APO devices' : 'Not applied';
    } catch (error) {
      roomApplied = previous;
      applyMessage = `Apply failed: ${error && error.message ? error.message : 'unknown error'}`;
    } finally {
      applyBusy = false;
      syncApplyUi();
    }
  }

  async function handleCopyConfig() {
    const text = refs.apoConfig.value;
    let copied = false;
    try {
      if (typeof navigator !== 'undefined' && navigator.clipboard && typeof navigator.clipboard.writeText === 'function') {
        await navigator.clipboard.writeText(text);
        copied = true;
      }
    } catch {
      copied = false;
    }
    if (!copied) {
      try {
        refs.apoConfig.focus();
        refs.apoConfig.select();
        if (typeof document.execCommand === 'function') copied = document.execCommand('copy');
      } catch {
        copied = false;
      }
    }
    refs.copyConfig.textContent = copied ? 'Copied' : 'Copy failed';
    clearTimeout(copyTimer);
    copyTimer = setTimeout(() => {
      copyTimer = null;
      if (refs && refs.copyConfig) refs.copyConfig.textContent = 'Copy';
    }, 1500);
  }

  function focusableElements() {
    return Array.from(refs.dialog.querySelectorAll(
      'button:not([disabled]), input:not([disabled]), select:not([disabled]), textarea:not([disabled]), canvas[tabindex], [tabindex]:not([tabindex="-1"])'
    ));
  }

  function trapFocus(event) {
    const items = focusableElements();
    if (items.length === 0) return;
    const first = items[0];
    const last = items[items.length - 1];
    const active = document.activeElement;
    if (event.shiftKey) {
      if (active === first || !refs.dialog.contains(active)) {
        event.preventDefault();
        last.focus();
      }
    } else if (active === last) {
      event.preventDefault();
      first.focus();
    }
  }

  function handleModalKeydown(event) {
    if (!open) return;
    const key = typeof event.key === 'string' ? event.key : '';
    const lower = key.toLowerCase();
    if ((event.ctrlKey || event.metaKey) && lower === 'z') {
      event.stopPropagation();
      return;
    }
    if (key === 'Delete') {
      event.stopPropagation();
      return;
    }
    if (key === 'Escape') {
      event.preventDefault();
      event.stopPropagation();
      closeRoom();
      return;
    }
    if (key === 'Tab') trapFocus(event);
  }

  function openRoom() {
    if (open) return;
    open = true;
    lastFocused = document.activeElement && typeof document.activeElement.focus === 'function'
      ? document.activeElement
      : null;
    overlay.hidden = false;
    if (document.body) document.body.classList.add('room-modal-open');
    recomputeDerived();
    syncControls();
    syncApplyUi();
    updateAllOutputs();
    void loadRoomState();
    const focusTarget = refs.close || refs.dialog;
    if (focusTarget && typeof focusTarget.focus === 'function') {
      try {
        focusTarget.focus();
      } catch {
        // Focus is best-effort.
      }
    }
  }

  function closeRoom() {
    if (!open) return;
    open = false;
    dragState = null;
    dragPending = null;
    if (configPreviewTimer !== null) {
      clearTimeout(configPreviewTimer);
      configPreviewTimer = null;
    }
    if (dragFrame !== null && typeof cancelAnimationFrame === 'function') {
      cancelAnimationFrame(dragFrame);
      dragFrame = null;
    }
    if (canvasFrame !== null && typeof cancelAnimationFrame === 'function') {
      cancelAnimationFrame(canvasFrame);
      canvasFrame = null;
    }
    stopAudio({ silent: true });
    setAudioStatus('Idle');
    overlay.hidden = true;
    if (document.body) document.body.classList.remove('room-modal-open');
    const target = lastFocused;
    lastFocused = null;
    if (target && typeof target.focus === 'function' && document.contains(target)) {
      try {
        target.focus();
      } catch {
        // Focus restore is best-effort.
      }
    }
  }

  function attachTrigger(element) {
    if (!element || typeof element.addEventListener !== 'function' || boundTriggers.has(element)) return;
    boundTriggers.add(element);
    element.addEventListener('click', (event) => {
      if (event && typeof event.preventDefault === 'function') event.preventDefault();
      openRoom();
    });
    if (typeof element.setAttribute === 'function') {
      element.setAttribute('aria-haspopup', 'dialog');
      element.setAttribute('aria-controls', MODAL_ID);
    }
  }

  const api = {
    open: openRoom,
    close: closeRoom,
    getRoom: () => normalizeRoomState(room),
    element: overlay
  };

  controller = { api, attachTrigger };
  if (trigger) attachTrigger(trigger);

  overlay.addEventListener('keydown', handleModalKeydown);
  document.addEventListener('keydown', (event) => {
    if (!open) return;
    if (event.key !== 'Escape') return;
    if (overlay.contains(event.target)) return;
    event.preventDefault();
    closeRoom();
  });

  if (typeof ResizeObserver === 'function') {
    const observer = new ResizeObserver(() => {
      if (open) scheduleCanvasRender();
    });
    observer.observe(overlay);
  }
  if (typeof window !== 'undefined' && typeof window.addEventListener === 'function') {
    window.addEventListener('resize', () => {
      if (open) scheduleCanvasRender();
    });
  }

  recomputeDerived();
  buildBandTable();
  syncControls();
  syncApplyUi();
  bindEvents();
  updateAllOutputs();
  void loadRoomState();

  return api;
}
