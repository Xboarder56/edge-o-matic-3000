// chart.js: one canvas drawing routine for the live chart and for a recording's chart.
// Arousal (line) against the limit (dashed) on one scale; pressure on its own scale behind them;
// motor speed as a strip along the bottom; events as vertical lines.

function cssVar(name) {
  return getComputedStyle(document.documentElement).getPropertyValue(name).trim();
}

function chartColors() {
  return {
    arousal: cssVar('--c-arousal'),
    limit: cssVar('--c-limit'),
    pressure: cssVar('--c-pressure'),
    motor: cssVar('--c-motor'),
    grid: cssVar('--c-grid'),
    text: cssVar('--muted'),
    event: cssVar('--c-event'),
  };
}

function niceStep(x) {
  const p = Math.pow(10, Math.floor(Math.log10(Math.max(x, 1e-9))));
  const f = x / p;
  return (f < 1.5 ? 1 : f < 3 ? 2 : f < 7 ? 5 : 10) * p;
}

/*
 * d: {t, arousal, limit, pressure, motor}: arrays of equal length, by time. Draws [t0, t1].
 * marks: [{t, label}]. xLabels(t0, t1): [{t, text}].
 */
function drawChart(canvas, d, t0, t1, marks, xLabels) {
  const dpr = window.devicePixelRatio || 1;
  const w = canvas.clientWidth;
  const ht = canvas.clientHeight;
  if (!w || !ht) return;
  const bw = Math.round(w * dpr);
  const bh = Math.round(ht * dpr);
  if (canvas.width !== bw || canvas.height !== bh) {
    canvas.width = bw;
    canvas.height = bh;
  }
  const ctx = canvas.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, ht);
  const col = chartColors();
  const left = 42;
  const top = 6;
  const pw = w - left - 6;
  const motorH = Math.max(22, (ht - 24) * 0.16);
  const mainH = ht - top - 20 - motorH - 6;
  const motorTop = top + mainH + 6;
  const span = Math.max(1, t1 - t0);
  const X = (t) => left + ((t - t0) / span) * pw;
  const n = d.t.length;

  let i0 = 0;
  while (i0 < n && d.t[i0] < t0) i0++;
  i0 = Math.max(0, i0 - 1);
  let amax = 0;
  let lmax = 0;
  let pmin = Infinity;
  let pmax = -Infinity;
  for (let i = i0; i < n; i++) {
    if (d.arousal[i] > amax) amax = d.arousal[i];
    if (d.limit[i] > lmax) lmax = d.limit[i];
    if (d.pressure[i] < pmin) pmin = d.pressure[i];
    if (d.pressure[i] > pmax) pmax = d.pressure[i];
  }
  const ymax = Math.max(100, amax * 1.05, lmax * 1.2);
  const Y = (v) => top + mainH - (Math.min(v, ymax) / ymax) * mainH;
  const prange = Math.max(20, pmax - pmin);
  const YP = (v) => top + mainH * 0.95 - ((v - pmin) / prange) * mainH * 0.85;
  const YM = (v) => motorTop + motorH - (v / 255) * motorH;

  ctx.font = '11px ' + cssVar('--font');
  ctx.lineWidth = 1;
  ctx.strokeStyle = col.grid;
  ctx.fillStyle = col.text;
  const step = niceStep(ymax / 4);
  ctx.beginPath();
  for (let v = 0; v <= ymax; v += step) {
    const y = Math.round(Y(v)) + 0.5;
    ctx.moveTo(left, y);
    ctx.lineTo(left + pw, y);
    ctx.fillText(String(v), 2, y + 4);
  }
  ctx.rect(left + 0.5, motorTop + 0.5, pw - 1, motorH - 1);
  ctx.stroke();
  ctx.fillText('motor', 2, motorTop + motorH / 2 + 4);

  // More points than pixels: draw one per half pixel, keeping each bucket's highest value.
  const stride = Math.max(1, Math.floor((n - i0) / (pw * 2)));
  const line = (arr, yf, color, width, dash, useMax) => {
    ctx.beginPath();
    ctx.strokeStyle = color;
    ctx.lineWidth = width;
    ctx.setLineDash(dash || []);
    let first = true;
    for (let i = i0; i < n; i += stride) {
      let v = arr[i];
      if (useMax) for (let j = i + 1; j < i + stride && j < n; j++) if (arr[j] > v) v = arr[j];
      const x = X(d.t[i]);
      const y = yf(v);
      if (first) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
      first = false;
    }
    ctx.stroke();
    ctx.setLineDash([]);
  };

  if (n - i0 > 1) {
    if (pmax >= pmin) line(d.pressure, YP, col.pressure, 1, null, false);
    line(d.limit, Y, col.limit, 1.5, [6, 4], false);
    line(d.arousal, Y, col.arousal, 2, null, true);
    // motor: filled
    ctx.beginPath();
    ctx.moveTo(X(d.t[i0]), motorTop + motorH);
    for (let i = i0; i < n; i += stride) {
      let v = d.motor[i];
      for (let j = i + 1; j < i + stride && j < n; j++) if (d.motor[j] > v) v = d.motor[j];
      ctx.lineTo(X(d.t[i]), YM(v));
    }
    ctx.lineTo(X(d.t[n - 1]), motorTop + motorH);
    ctx.closePath();
    ctx.fillStyle = col.motor;
    ctx.globalAlpha = 0.55;
    ctx.fill();
    ctx.globalAlpha = 1;
  }

  ctx.fillStyle = col.event;
  ctx.strokeStyle = col.event;
  ctx.lineWidth = 1;
  for (const m of marks || []) {
    if (m.t < t0 || m.t > t1) continue;
    const x = Math.round(X(m.t)) + 0.5;
    ctx.beginPath();
    ctx.moveTo(x, top);
    ctx.lineTo(x, motorTop + motorH);
    ctx.stroke();
    ctx.fillText(m.label, Math.min(x + 3, w - 40), top + 11);
  }

  ctx.fillStyle = col.text;
  for (const l of xLabels(t0, t1)) {
    const x = X(l.t);
    const tw = ctx.measureText(l.text).width;
    ctx.fillText(l.text, Math.max(left, Math.min(x - tw / 2, w - tw - 2)), ht - 4);
  }
}

// Live chart: the last 15, 30 or 60 s of readings, redrawn at most once a frame while visible.
class LiveChart {
  constructor(canvas) {
    this.canvas = canvas;
    this.windowMs = store_get('chartWindow', 30000);
    this.visible = false;
    this.raf = 0;
    this.reset();
    if (window.ResizeObserver) new ResizeObserver(() => this.redraw()).observe(canvas);
  }

  reset() {
    this.d = { t: [], arousal: [], limit: [], pressure: [], motor: [] };
    this.marks = [];
    this.lastT = null;
  }

  push(r) {
    const t = r.sampleMs != null ? r.sampleMs : r.millis;
    if (typeof t !== 'number') return;
    if (this.lastT != null && t < this.lastT - 2000) this.reset(); // the device restarted
    if (this.lastT != null && t <= this.lastT) return; // the same sample again
    const d = this.d;
    d.t.push(t);
    d.arousal.push(r.arousal || 0);
    d.limit.push(r.threshold != null ? r.threshold : (store.config && store.config.sensitivity_threshold) || 0);
    d.pressure.push(r.pressure || 0);
    d.motor.push(r.motor || 0);
    this.lastT = t;
    // Keep about two minutes at 30 Hz; trim in blocks.
    if (d.t.length > 4000) for (const k in d) d[k].splice(0, 500);
    this.redraw();
  }

  mark(t, label) {
    this.marks.push({ t, label });
    if (this.marks.length > 60) this.marks.shift();
    this.redraw();
  }

  redraw() {
    if (!this.visible || this.raf) return;
    this.raf = requestAnimationFrame(() => {
      this.raf = 0;
      const t1 = this.lastT || 0;
      drawChart(this.canvas, this.d, t1 - this.windowMs, t1, this.marks, (a, b) => {
        const out = [];
        const s = (b - a) / 1000;
        const st = s > 40 ? 15 : s > 20 ? 10 : 5;
        for (let k = st; k < s; k += st) out.push({ t: b - k * 1000, text: '-' + k + ' s' });
        return out;
      });
    });
  }
}

// x-axis labels for a recording: minutes:seconds from its start.
function clockLabels(a, b) {
  const out = [];
  const st = niceStep((b - a) / 6000) * 1000;
  for (let t = Math.ceil(a / st) * st; t <= b; t += st) out.push({ t, text: fmtDur(t) });
  return out;
}
