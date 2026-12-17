/*
 * Equalizer APO Studio room simulator charts.
 * Pure canvas 2D helpers: no DOM queries, no global state, deterministic output.
 * Callers own the canvas backing size / devicePixelRatio transform and pass CSS pixels.
 */

const PANEL_BG = '#080d12';
const PANEL_BORDER = '#1f2b37';
const GRID = '#18242e';
const GRID_STRONG = '#263643';
const AXIS = '#354553';
const TEXT = '#e6edf5';
const TEXT_SOFT = '#96a4b5';
const TEXT_MUTED = '#718397';
const CYAN = '#67e8f9';
const CYAN_DIM = '#22d3ee';
const CYAN_FILL = 'rgba(103, 232, 249, 0.72)';
const CYAN_AREA = 'rgba(103, 232, 249, 0.12)';
const AMBER = '#fbbf24';
const AMBER_FILL = 'rgba(251, 191, 36, 0.72)';
const FONT = '11px "Segoe UI", system-ui, sans-serif';

const FREQ_MIN = 20;
const FREQ_MAX = 20000;
const FREQ_SPAN = Math.log(FREQ_MAX / FREQ_MIN);
const FREQ_TICKS = [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000];
const FREQ_LABELS = ['20', '50', '100', '200', '500', '1k', '2k', '5k', '10k', '20k'];

function finite(value, fallback = 0) {
  const number = Number(value);
  return Number.isFinite(number) ? number : fallback;
}

function clamp(value, min, max) {
  if (!Number.isFinite(value)) return min;
  return Math.min(max, Math.max(min, value));
}

function formatFrequency(hz) {
  const f = finite(hz, 0);
  if (f >= 1000) {
    const k = f / 1000;
    return `${Number.isInteger(k) ? k : k.toFixed(1)} kHz`;
  }
  return `${Math.round(f)} Hz`;
}

function formatTick(value, step) {
  const v = finite(value, 0);
  const decimals = step >= 1 ? 0 : step >= 0.1 ? 1 : 2;
  return v.toFixed(decimals);
}

function niceStep(span, targetTicks = 4) {
  const safeSpan = Math.abs(finite(span, 0));
  if (!(safeSpan > 0)) return 1;
  const raw = safeSpan / Math.max(1, targetTicks);
  const magnitude = Math.pow(10, Math.floor(Math.log10(raw)));
  const normalized = raw / magnitude;
  let multiple = 10;
  if (normalized <= 1) multiple = 1;
  else if (normalized <= 2) multiple = 2;
  else if (normalized <= 2.5) multiple = 2.5;
  else if (normalized <= 5) multiple = 5;
  return multiple * magnitude;
}

function niceBounds(min, max, targetTicks = 4) {
  let lo = finite(min, 0);
  let hi = finite(max, 0);
  if (!(hi > lo)) hi = lo + 1;
  const step = niceStep(hi - lo, targetTicks);
  const niceLo = Math.floor(lo / step) * step;
  let niceHi = Math.ceil(hi / step) * step;
  if (!(niceHi > niceLo)) niceHi = niceLo + step;
  return { min: niceLo, max: niceHi, step };
}

function freqToX(frequency, left, right) {
  const f = finite(frequency, FREQ_MIN);
  const ratio = clamp(Math.log(clamp(f, FREQ_MIN, FREQ_MAX) / FREQ_MIN) / FREQ_SPAN, 0, 1);
  return left + ratio * (right - left);
}

function setFont(ctx) {
  ctx.font = FONT;
  ctx.lineWidth = 1;
  ctx.globalAlpha = 1;
  ctx.shadowBlur = 0;
}

function measure(ctx, text) {
  if (typeof ctx.measureText === 'function') {
    const metrics = ctx.measureText(text);
    if (metrics && Number.isFinite(metrics.width)) return metrics.width;
  }
  return String(text).length * 6;
}

function roundedRectPath(ctx, x, y, w, h, radius) {
  const r = Math.min(finite(radius, 4), w / 2, h / 2);
  ctx.beginPath();
  ctx.moveTo(x + r, y);
  ctx.lineTo(x + w - r, y);
  ctx.quadraticCurveTo(x + w, y, x + w, y + r);
  ctx.lineTo(x + w, y + h - r);
  ctx.quadraticCurveTo(x + w, y + h, x + w - r, y + h);
  ctx.lineTo(x + r, y + h);
  ctx.quadraticCurveTo(x, y + h, x, y + h - r);
  ctx.lineTo(x, y + r);
  ctx.quadraticCurveTo(x, y, x + r, y);
  ctx.closePath();
}

function drawPill(ctx, text, x, y, options = {}) {
  const label = String(text);
  const bg = options.bg || 'rgba(8, 13, 18, 0.88)';
  const fg = options.fg || TEXT;
  const padX = 6;
  const padY = 3;
  const width = measure(ctx, label) + padX * 2;
  const height = 17;
  const bounds = options.bounds || null;
  let left = finite(x, 0);
  let top = finite(y, 0);
  if (bounds) {
    left = clamp(left, bounds.left, Math.max(bounds.left, bounds.right - width));
    top = clamp(top, bounds.top, Math.max(bounds.top, bounds.bottom - height));
  }
  if (!Number.isFinite(left) || !Number.isFinite(top) || width <= 0 || height <= 0) return;
  ctx.fillStyle = bg;
  roundedRectPath(ctx, left, top, width, height, 4);
  ctx.fill();
  ctx.strokeStyle = options.border || PANEL_BORDER;
  ctx.stroke();
  ctx.fillStyle = fg;
  ctx.textAlign = 'left';
  ctx.textBaseline = 'middle';
  ctx.fillText(label, left + padX, top + height / 2 + 0.5);
}

function drawPanel(ctx, width, height) {
  const w = finite(width, 0);
  const h = finite(height, 0);
  if (!ctx || !(w > 0) || !(h > 0)) return null;
  ctx.save();
  setFont(ctx);
  ctx.fillStyle = PANEL_BG;
  ctx.fillRect(0, 0, w, h);
  if (w >= 8 && h >= 8) {
    ctx.strokeStyle = PANEL_BORDER;
    ctx.strokeRect(0.5, 0.5, Math.max(0, w - 1), Math.max(0, h - 1));
  }
  return { width: w, height: h };
}

function chartLayout(width, height, options = {}) {
  const w = finite(width, 0);
  const h = finite(height, 0);
  const compact = w < 320 || h < 190;
  const margins = options.margins || (compact
    ? { left: 38, right: 12, top: 34, bottom: 27 }
    : { left: 48, right: 20, top: 40, bottom: 34 });
  const left = margins.left;
  const right = w - margins.right;
  const top = margins.top;
  const bottom = h - margins.bottom;
  if (!(right - left >= 16) || !(bottom - top >= 16)) return null;
  return { width: w, height: h, left, right, top, bottom, compact };
}

function drawTitle(ctx, layout, title, subtitle) {
  const { left, top, right } = layout;
  ctx.fillStyle = TEXT;
  ctx.textAlign = 'left';
  ctx.textBaseline = 'middle';
  ctx.font = FONT;
  ctx.fillText(title, left, 13);
  if (subtitle && right - left > 200) {
    ctx.fillStyle = TEXT_SOFT;
    ctx.textAlign = 'right';
    ctx.fillText(subtitle, right, 13);
  }
}

function drawNoData(ctx, layout, message) {
  const cx = (layout.left + layout.right) / 2;
  const cy = (layout.top + layout.bottom) / 2;
  ctx.fillStyle = TEXT_MUTED;
  ctx.font = FONT;
  ctx.textAlign = 'center';
  ctx.textBaseline = 'middle';
  ctx.fillText(message, cx, cy);
}

function drawAxesLabels(ctx, layout, xLabel, yLabel) {
  const { left, right, bottom, compact } = layout;
  ctx.font = FONT;
  ctx.fillStyle = TEXT_MUTED;
  ctx.textBaseline = 'middle';
  ctx.textAlign = 'right';
  ctx.fillText(yLabel, left - 6, 13);
  if (!compact) {
    ctx.textAlign = 'center';
    ctx.fillText(xLabel, (left + right) / 2, bottom + 20);
  }
}

/* ------------------------------------------------------------------ */
/* Ear resonance chart                                                */
/* ------------------------------------------------------------------ */

function extractResonancePoints(curve) {
  const rawGains = Array.isArray(curve && curve.gainDb)
    ? curve.gainDb
    : Array.isArray(curve) ? curve : [];
  const rawFreqs = curve && Array.isArray(curve.frequencies) ? curve.frequencies : null;
  const count = rawGains.length;
  const points = [];
  for (let i = 0; i < count; i += 1) {
    const gain = Number(rawGains[i]);
    if (!Number.isFinite(gain)) continue;
    let frequency = rawFreqs ? Number(rawFreqs[i]) : (count > 1
      ? FREQ_MIN * Math.pow(FREQ_MAX / FREQ_MIN, i / (count - 1))
      : 1000);
    if (!Number.isFinite(frequency) || frequency <= 0) continue;
    points.push({ frequencyHz: clamp(frequency, FREQ_MIN, FREQ_MAX), gainDb: gain });
  }
  points.sort((a, b) => a.frequencyHz - b.frequencyHz);
  return points;
}

function pickResonancePeak(curve, points) {
  const peaks = curve && Array.isArray(curve.peaks) ? curve.peaks : [];
  let best = null;
  for (const peak of peaks) {
    if (!peak || typeof peak !== 'object') continue;
    const frequencyHz = Number(peak.frequencyHz);
    const gainDb = Number(peak.gainDb);
    if (!Number.isFinite(frequencyHz) || !Number.isFinite(gainDb) || frequencyHz <= 0) continue;
    if (!best || gainDb > best.gainDb) best = { frequencyHz, gainDb };
  }
  if (best) return best;
  for (const point of points) {
    if (!best || point.gainDb > best.gainDb) best = point;
  }
  return best;
}

export function drawEarResonanceChart(ctx, width, height, curve, options = {}) {
  const panel = drawPanel(ctx, width, height);
  if (!panel) return;
  const layout = chartLayout(panel.width, panel.height);
  if (!layout) {
    ctx.restore();
    return;
  }
  const points = extractResonancePoints(curve);
  const peak = pickResonancePeak(curve, points);
  const quarterWave = Number(curve && curve.quarterWaveHz);
  const quarterLabel = Number.isFinite(quarterWave) && quarterWave > 0
    ? `Quarter-wave ${formatFrequency(quarterWave)}`
    : '';
  const subtitle = peak
    ? `Peak ${formatFrequency(peak.frequencyHz)}  ${peak.gainDb >= 0 ? '+' : ''}${finite(peak.gainDb, 0).toFixed(1)} dB`
    : quarterLabel;
  drawTitle(ctx, layout, options.title || 'Ear resonance', options.subtitle || subtitle);
  drawAxesLabels(ctx, layout, 'Frequency (Hz)', 'Gain (dB)');

  if (points.length === 0) {
    drawNoData(ctx, layout, 'No resonance data');
    ctx.restore();
    return;
  }

  let dataMin = 0;
  let dataMax = 0;
  for (const point of points) {
    if (point.gainDb < dataMin) dataMin = point.gainDb;
    if (point.gainDb > dataMax) dataMax = point.gainDb;
  }
  const span = Math.max(6, dataMax - dataMin);
  const bounds = niceBounds(dataMin - span * 0.12, dataMax + span * 0.12, 4);
  const yMin = bounds.min;
  const yMax = bounds.max;
  const { left, right, top, bottom } = layout;

  const gainToY = (gain) => {
    const safeGain = clamp(finite(gain, 0), yMin, yMax);
    return bottom - ((safeGain - yMin) / (yMax - yMin)) * (bottom - top);
  };

  // Horizontal grid + dB labels.
  const tickCount = Math.max(1, Math.round((yMax - yMin) / bounds.step));
  for (let i = 0; i <= tickCount; i += 1) {
    const value = yMin + i * bounds.step;
    const y = gainToY(value);
    if (!Number.isFinite(y)) continue;
    ctx.strokeStyle = Math.abs(value) < 1e-9 ? GRID_STRONG : GRID;
    ctx.beginPath();
    ctx.moveTo(left, y);
    ctx.lineTo(right, y);
    ctx.stroke();
    ctx.fillStyle = TEXT_MUTED;
    ctx.font = FONT;
    ctx.textAlign = 'right';
    ctx.textBaseline = 'middle';
    ctx.fillText(`${value > 0 ? '+' : ''}${value.toFixed(bounds.step < 1 ? 1 : 0)}`, left - 6, y);
  }

  // Vertical log-frequency grid + labels.
  for (let i = 0; i < FREQ_TICKS.length; i += 1) {
    const x = freqToX(FREQ_TICKS[i], left, right);
    if (!Number.isFinite(x)) continue;
    ctx.strokeStyle = FREQ_TICKS[i] === 1000 ? GRID_STRONG : GRID;
    ctx.beginPath();
    ctx.moveTo(x, top);
    ctx.lineTo(x, bottom);
    ctx.stroke();
    ctx.fillStyle = TEXT_MUTED;
    ctx.font = FONT;
    ctx.textAlign = i === 0 ? 'left' : i === FREQ_TICKS.length - 1 ? 'right' : 'center';
    ctx.textBaseline = 'top';
    ctx.fillText(FREQ_LABELS[i], x, bottom + 5);
  }

  // Curve area + line.
  if (points.length >= 2) {
    ctx.beginPath();
    let started = false;
    for (const point of points) {
      const x = freqToX(point.frequencyHz, left, right);
      const y = gainToY(point.gainDb);
      if (!Number.isFinite(x) || !Number.isFinite(y)) continue;
      if (!started) {
        ctx.moveTo(x, y);
        started = true;
      } else {
        ctx.lineTo(x, y);
      }
    }
    if (started) {
      const lastX = freqToX(points[points.length - 1].frequencyHz, left, right);
      const firstX = freqToX(points[0].frequencyHz, left, right);
      const zeroY = gainToY(clamp(0, yMin, yMax));
      ctx.lineTo(lastX, zeroY);
      ctx.lineTo(firstX, zeroY);
      ctx.closePath();
      ctx.fillStyle = CYAN_AREA;
      ctx.fill();
    }
  }

  ctx.beginPath();
  let started = false;
  for (const point of points) {
    const x = freqToX(point.frequencyHz, left, right);
    const y = gainToY(point.gainDb);
    if (!Number.isFinite(x) || !Number.isFinite(y)) continue;
    if (!started) {
      ctx.moveTo(x, y);
      started = true;
    } else {
      ctx.lineTo(x, y);
    }
  }
  if (started) {
    ctx.strokeStyle = CYAN;
    ctx.lineWidth = 1.8;
    ctx.lineJoin = 'round';
    ctx.lineCap = 'round';
    ctx.stroke();
    ctx.lineWidth = 1;
  }

  // Peak marker (amber) with a readable label.
  if (peak) {
    const px = freqToX(peak.frequencyHz, left, right);
    const py = gainToY(peak.gainDb);
    if (Number.isFinite(px) && Number.isFinite(py)) {
      ctx.beginPath();
      ctx.arc(px, py, 3.5, 0, Math.PI * 2);
      ctx.fillStyle = PANEL_BG;
      ctx.fill();
      ctx.strokeStyle = AMBER;
      ctx.lineWidth = 1.6;
      ctx.stroke();
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.arc(px, py, 1.6, 0, Math.PI * 2);
      ctx.fillStyle = AMBER;
      ctx.fill();
      const label = `${formatFrequency(peak.frequencyHz)}  ${peak.gainDb >= 0 ? '+' : ''}${peak.gainDb.toFixed(1)} dB`;
      const labelY = py - 8 < top + 5 ? py + 10 : py - 22;
      drawPill(ctx, label, px - measure(ctx, label) / 2 - 6, labelY, {
        fg: AMBER,
        border: 'rgba(251, 191, 36, 0.35)',
        bounds: { left: left + 2, right: right - 2, top: top - 12, bottom: bottom - 18 }
      });
    }
  }

  // Quarter-wave reference marker if supplied and distinct from the peak.
  if (Number.isFinite(quarterWave) && quarterWave > 0 && (!peak || Math.abs(quarterWave - peak.frequencyHz) > 150)) {
    const qx = freqToX(quarterWave, left, right);
    if (Number.isFinite(qx)) {
      ctx.strokeStyle = 'rgba(251, 191, 36, 0.35)';
      if (typeof ctx.setLineDash === 'function') ctx.setLineDash([3, 3]);
      ctx.beginPath();
      ctx.moveTo(qx, top);
      ctx.lineTo(qx, bottom);
      ctx.stroke();
      if (typeof ctx.setLineDash === 'function') ctx.setLineDash([]);
      ctx.fillStyle = TEXT_SOFT;
      ctx.font = FONT;
      ctx.textAlign = qx > (left + right) / 2 ? 'right' : 'left';
      ctx.textBaseline = 'top';
      ctx.fillText(quarterLabel, qx + (qx > (left + right) / 2 ? -4 : 4), top + 3);
    }
  } else if (curve && curve.quarterWaveHz && !peak) {
    // Keep quarter-wave frequency discoverable even when the label is not drawn on the plot.
    ctx.fillStyle = TEXT_MUTED;
    ctx.font = FONT;
    ctx.textAlign = 'left';
    ctx.textBaseline = 'top';
    ctx.fillText(quarterLabel, left + 4, top + 3);
  }

  ctx.restore();
}

/* ------------------------------------------------------------------ */
/* Decay / RT60 chart                                                 */
/* ------------------------------------------------------------------ */

function extractDecayBands(metrics) {
  const bands = Array.isArray(metrics && metrics.bands) ? metrics.bands : Array.isArray(metrics) ? metrics : [];
  const rows = [];
  for (const band of bands) {
    if (!band || typeof band !== 'object') continue;
    const frequencyHz = Number(band.frequencyHz);
    if (!Number.isFinite(frequencyHz) || frequencyHz <= 0) continue;
    let rt60 = Number(band.rt60Sabine);
    if (!Number.isFinite(rt60)) rt60 = Number(band.rt60Eyring);
    if (!Number.isFinite(rt60) || rt60 < 0) rt60 = null;
    let reflections = Number(band.reflectionsBefore60Db);
    if (!Number.isFinite(reflections) || reflections < 0) {
      const rate = Number(band.reflectionRatePerSec);
      reflections = rt60 !== null && Number.isFinite(rate) && rate >= 0 ? rate * rt60 : null;
    }
    if (rt60 === null && reflections === null) continue;
    rows.push({ frequencyHz, rt60, reflections });
  }
  rows.sort((a, b) => a.frequencyHz - b.frequencyHz);
  return rows;
}

export function drawDecayChart(ctx, width, height, metrics, options = {}) {
  const panel = drawPanel(ctx, width, height);
  if (!panel) return;
  const layout = chartLayout(panel.width, panel.height, {
    margins: panel.width < 320 || panel.height < 190
      ? { left: 38, right: 38, top: 34, bottom: 27 }
      : { left: 46, right: 46, top: 40, bottom: 34 }
  });
  if (!layout) {
    ctx.restore();
    return;
  }
  const rows = extractDecayBands(metrics);
  drawTitle(ctx, layout, options.title || 'Decay by band', options.subtitle || 'RT60 and reflections to -60 dB');
  drawAxesLabels(ctx, layout, 'Frequency (Hz)', 'RT60 (s)');
  if (rows.length === 0) {
    ctx.fillStyle = TEXT_MUTED;
    ctx.font = FONT;
    ctx.textAlign = 'right';
    ctx.textBaseline = 'middle';
    ctx.fillText('Refl.', layout.right + 34, 13);
    drawNoData(ctx, layout, 'No band data');
    ctx.restore();
    return;
  }

  let maxRt60 = 0;
  let maxReflections = 0;
  for (const row of rows) {
    if (row.rt60 !== null && row.rt60 > maxRt60) maxRt60 = row.rt60;
    if (row.reflections !== null && row.reflections > maxReflections) maxReflections = row.reflections;
  }
  const rtBounds = niceBounds(0, Math.max(0.1, maxRt60) * 1.08, 4);
  if (rtBounds.min < 0) rtBounds.min = 0;
  const reflTop = Math.max(1, niceBounds(0, Math.max(1, maxReflections) * 1.08, 4).max);
  const { left, right, top, bottom } = layout;

  const rtToY = (value) => {
    const ratio = clamp(finite(value, 0) / Math.max(1e-9, rtBounds.max), 0, 1);
    return bottom - ratio * (bottom - top);
  };
  const reflToY = (value) => {
    const ratio = clamp(finite(value, 0) / Math.max(1e-9, reflTop), 0, 1);
    return bottom - ratio * (bottom - top);
  };

  // Horizontal grid + left RT60 labels + right reflection labels.
  const rtTicks = Math.max(1, Math.round(rtBounds.max / rtBounds.step));
  for (let i = 0; i <= rtTicks; i += 1) {
    const value = i * rtBounds.step;
    const y = rtToY(value);
    if (!Number.isFinite(y)) continue;
    ctx.strokeStyle = value === 0 ? GRID_STRONG : GRID;
    ctx.beginPath();
    ctx.moveTo(left, y);
    ctx.lineTo(right, y);
    ctx.stroke();
    ctx.fillStyle = TEXT_MUTED;
    ctx.font = FONT;
    ctx.textAlign = 'right';
    ctx.textBaseline = 'middle';
    ctx.fillText(formatTick(value, rtBounds.step), left - 6, y);
    const reflValue = rtBounds.max > 0 ? (value / rtBounds.max) * reflTop : 0;
    ctx.textAlign = 'left';
    ctx.fillText(reflTop >= 10 ? String(Math.round(reflValue)) : reflValue.toFixed(1), right + 6, y);
  }

  // Vertical grid at each band frequency (log-spaced).
  const centers = rows.map((row) => freqToX(row.frequencyHz, left, right));
  const spacing = [];
  for (let i = 0; i < rows.length; i += 1) {
    const prev = i === 0 ? left : (centers[i - 1] + centers[i]) / 2;
    const next = i === rows.length - 1 ? right : (centers[i] + centers[i + 1]) / 2;
    spacing.push(Math.max(0, next - prev));
  }

  for (let i = 0; i < rows.length; i += 1) {
    const x = centers[i];
    if (!Number.isFinite(x)) continue;
    ctx.strokeStyle = rows[i].frequencyHz === 1000 ? GRID_STRONG : GRID;
    ctx.beginPath();
    ctx.moveTo(x, top);
    ctx.lineTo(x, bottom);
    ctx.stroke();
    const widthForLabel = spacing[i];
    if (layout.compact && widthForLabel < 30) continue;
    ctx.fillStyle = TEXT_MUTED;
    ctx.font = FONT;
    ctx.textAlign = 'center';
    ctx.textBaseline = 'top';
    ctx.fillText(FREQ_LABELS[FREQ_TICKS.indexOf(rows[i].frequencyHz)] || formatFrequency(rows[i].frequencyHz), x, bottom + 5);
  }

  // Side-by-side bars per band: cyan RT60, amber reflection count.
  for (let i = 0; i < rows.length; i += 1) {
    const row = rows[i];
    const x = centers[i];
    if (!Number.isFinite(x)) continue;
    const slot = clamp(spacing[i] * 0.72, 1, 26);
    const gap = slot >= 4 ? 1.5 : 0.5;
    const barWidth = Math.max(1, (slot - gap) / 2);
    const leftX = x - slot / 2;
    const rightX = leftX + barWidth + gap;

    if (row.rt60 !== null) {
      const y = rtToY(row.rt60);
      const h = Math.max(0.5, bottom - y);
      ctx.fillStyle = CYAN_FILL;
      if (Number.isFinite(leftX) && Number.isFinite(y) && Number.isFinite(h)) {
        ctx.fillRect(leftX, bottom - h, barWidth, h);
      }
    }
    if (row.reflections !== null) {
      const y = reflToY(row.reflections);
      const h = Math.max(0.5, bottom - y);
      ctx.fillStyle = AMBER_FILL;
      if (Number.isFinite(rightX) && Number.isFinite(y) && Number.isFinite(h)) {
        ctx.fillRect(rightX, bottom - h, barWidth, h);
      }
    }
  }

  // Axis line and top-right unit hint.
  ctx.strokeStyle = AXIS;
  ctx.beginPath();
  ctx.moveTo(left, bottom);
  ctx.lineTo(right, bottom);
  ctx.stroke();
  ctx.font = FONT;
  ctx.fillStyle = TEXT_MUTED;
  ctx.textAlign = 'right';
  ctx.textBaseline = 'middle';
  ctx.fillText(options.rightLabel || 'Refl.', right + 34, 13);

  // Legend in the top margin when there is room.
  if (right - left > 240) {
    const legendY = layout.compact ? top - 10 : top - 14;
    ctx.font = FONT;
    ctx.textBaseline = 'middle';
    let lx = left;
    ctx.fillStyle = CYAN_FILL;
    ctx.fillRect(lx, legendY - 3, 8, 6);
    ctx.fillStyle = TEXT_SOFT;
    ctx.textAlign = 'left';
    ctx.fillText(options.rt60Label || 'RT60 (s)', lx + 12, legendY);
    lx += 12 + measure(ctx, options.rt60Label || 'RT60 (s)') + 14;
    ctx.fillStyle = AMBER_FILL;
    ctx.fillRect(lx, legendY - 3, 8, 6);
    ctx.fillStyle = TEXT_SOFT;
    ctx.fillText(options.reflectionsLabel || 'Reflections to -60 dB', lx + 12, legendY);
  }

  ctx.restore();
}

/* ------------------------------------------------------------------ */
/* Reflection order chart                                             */
/* ------------------------------------------------------------------ */

function extractOrderRows(summary) {
  const raw = Array.isArray(summary && summary.byOrder)
    ? summary.byOrder
    : Array.isArray(summary) ? summary : [];
  const map = new Map();
  for (const entry of raw) {
    if (!entry || typeof entry !== 'object') continue;
    const order = Number(entry.order);
    const count = Number(entry.count);
    if (!Number.isFinite(order) || !Number.isFinite(count) || order < 0 || count < 0) continue;
    const key = Math.round(order);
    map.set(key, (map.get(key) || 0) + Math.max(0, Math.round(count)));
  }
  const rows = [...map.entries()]
    .map(([order, count]) => ({ order, count }))
    .sort((a, b) => a.order - b.order);
  return rows;
}

export function drawReflectionOrderChart(ctx, width, height, summary, options = {}) {
  const panel = drawPanel(ctx, width, height);
  if (!panel) return;
  const layout = chartLayout(panel.width, panel.height);
  if (!layout) {
    ctx.restore();
    return;
  }
  const rows = extractOrderRows(summary);
  const totalPaths = Number(summary && summary.totalPaths);
  let subtitle = '';
  if (Number.isFinite(totalPaths)) {
    const totalRefl = Number(summary && summary.totalReflections);
    subtitle = Number.isFinite(totalRefl)
      ? `${Math.max(0, Math.round(totalPaths))} paths  ${Math.max(0, Math.round(totalRefl))} reflections`
      : `${Math.max(0, Math.round(totalPaths))} paths`;
  }
  drawTitle(ctx, layout, options.title || 'Reflection paths by order', options.subtitle || subtitle);
  drawAxesLabels(ctx, layout, 'Reflection order', 'Paths');

  if (rows.length === 0) {
    drawNoData(ctx, layout, 'No reflection paths');
    ctx.restore();
    return;
  }

  let maxCount = 0;
  let total = 0;
  for (const row of rows) {
    if (row.count > maxCount) maxCount = row.count;
    total += row.count;
  }
  const bounds = niceBounds(0, Math.max(1, maxCount) * 1.08, 4);
  const yMin = 0;
  const yMax = Math.max(1, bounds.max);
  const step = bounds.step >= 1 ? Math.max(1, Math.round(bounds.step)) : 1;
  const { left, right, top, bottom } = layout;
  const plotWidth = right - left;
  const plotHeight = bottom - top;
  const slot = plotWidth / rows.length;
  const barGap = slot >= 10 ? Math.min(10, slot * 0.22) : 1;
  const barWidth = Math.max(1, slot - barGap);

  const countToY = (count) => bottom - (clamp(finite(count, 0), yMin, yMax) / yMax) * plotHeight;

  // Horizontal grid + integer path labels.
  const maxTick = Math.max(1, Math.floor(yMax / step));
  for (let i = 0; i <= maxTick; i += 1) {
    const value = i * step;
    const y = countToY(value);
    if (!Number.isFinite(y)) continue;
    ctx.strokeStyle = value === 0 ? GRID_STRONG : GRID;
    ctx.beginPath();
    ctx.moveTo(left, y);
    ctx.lineTo(right, y);
    ctx.stroke();
    ctx.fillStyle = TEXT_MUTED;
    ctx.font = FONT;
    ctx.textAlign = 'right';
    ctx.textBaseline = 'middle';
    ctx.fillText(String(Math.round(value)), left - 6, y);
  }

  // Bars.
  let peakRow = null;
  let peakIndex = -1;
  for (let i = 0; i < rows.length; i += 1) {
    if (!peakRow || rows[i].count > peakRow.count) {
      peakRow = rows[i];
      peakIndex = i;
    }
  }
  for (let i = 0; i < rows.length; i += 1) {
    const row = rows[i];
    const x = left + slot * i + barGap / 2;
    const y = countToY(row.count);
    const h = Math.max(row.count > 0 ? 1 : 0, bottom - y);
    if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(h)) continue;
    ctx.fillStyle = row.count > 0 ? CYAN_FILL : 'rgba(113, 131, 151, 0.35)';
    if (row.count > 0) {
      ctx.fillRect(x, bottom - h, barWidth, h);
      // Thin amber cap on the highest order bar for a Studio-style accent.
      ctx.fillStyle = i === peakIndex && maxCount > 0 ? AMBER : CYAN;
      ctx.fillRect(x, bottom - h, barWidth, Math.min(2, h));
    } else {
      ctx.fillRect(x, bottom - 1, barWidth, 1);
    }
  }

  // X labels for orders; thin out on narrow plots.
  const labelStride = slot < 22 ? Math.ceil(22 / Math.max(1, slot)) : 1;
  for (let i = 0; i < rows.length; i += 1) {
    if (i % labelStride !== 0 && i !== rows.length - 1) continue;
    const x = left + slot * (i + 0.5);
    if (!Number.isFinite(x)) continue;
    ctx.fillStyle = TEXT_MUTED;
    ctx.font = FONT;
    ctx.textAlign = 'center';
    ctx.textBaseline = 'top';
    ctx.fillText(`O${rows[i].order}`, x, bottom + 5);
  }

  // Axis line.
  ctx.strokeStyle = AXIS;
  ctx.beginPath();
  ctx.moveTo(left, bottom);
  ctx.lineTo(right, bottom);
  ctx.stroke();

  // Peak annotation pill if it fits.
  if (peakRow && maxCount > 0 && plotWidth >= 140 && plotHeight >= 60) {
    const peakIndex = rows.findIndex((row) => row.order === peakRow.order);
    if (peakIndex >= 0) {
      const px = left + slot * (peakIndex + 0.5);
      const py = countToY(peakRow.count);
      const label = `Order ${peakRow.order}: ${peakRow.count}`;
      const textWidth = measure(ctx, label) + 12;
      drawPill(ctx, label, px - textWidth / 2, py - 22, {
        fg: AMBER,
        border: 'rgba(251, 191, 36, 0.35)',
        bounds: { left: left + 2, right: right - 2, top: top - 4, bottom: bottom - 18 }
      });
    }
  }

  if (right - left > 260 && total > 0) {
    ctx.fillStyle = TEXT_MUTED;
    ctx.font = FONT;
    ctx.textAlign = 'right';
    ctx.textBaseline = 'middle';
    ctx.fillText(`${total} total`, right, 13);
  }

  ctx.restore();
}
