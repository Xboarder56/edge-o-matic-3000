// page_recordings.js: start and stop the SD-card recording, marks, the list of recordings,
// downloads (logGet, 2 KB at a time, each piece checked against its CRC-32) and a quick chart.

const LOG_PIECE = 2048;

const pageRecordings = {
  id: 'recordings',
  title: 'Recordings',
  icon: 'rec',
  job: null,
  build(fs, free) {
    this.status = h('p', { text: '-' });
    this.startBtn = h('button.primary', { type: 'button', text: 'Start recording', onclick: (e) => busy(e.currentTarget, () => this.start(), 'Start') });
    this.stopBtn = h('button.danger', { type: 'button', text: 'Stop recording', onclick: (e) => busy(e.currentTarget, () => this.stop(), 'Stop') });
    this.marks = h('div.marks', null, [1, 2, 3, 4, 5, 6, 7, 8, 9].map((i) => h('button', { type: 'button', text: String(i), 'aria-label': 'Mark ' + i, onclick: (e) => busy(e.currentTarget, () => this.mark(i), 'Mark') })));
    this.list = h('div.table-wrap');
    this.more = h('button', { type: 'button', text: 'Load more', hidden: true, onclick: (e) => busy(e.currentTarget, () => this.load(true), 'Recordings') });
    this.jobCard = h('div.card', { hidden: true });
    this.chartCard = h('div.card', { hidden: true });
    add(fs,
      h('div.card', null, h('h2', { text: 'SD-card recording' }), this.status, h('div.row', null, this.startBtn, this.stopBtn),
        h('h3', { text: 'Marks' }), h('p.small.muted', { text: 'Writes mark1 to mark9 into the running recording, to note a moment.' }), this.marks),
      h('div.card', null,
        h('div.row', null, h('h2.grow', { text: 'Recordings on the card' }), h('button.small', { type: 'button', text: 'Refresh', onclick: (e) => busy(e.currentTarget, () => this.load(false), 'Recordings') })),
        this.list, this.more));
    // Outside the fieldset: Cancel must work while the connection is down.
    add(free, this.jobCard, this.chartCard);
    store.on('state', () => this.renderStatus());
    store.on('event', (e) => e.name === 'mark' && onPage('recordings') && toast('Mark ' + e.value + (e.recording ? ' written.' : ': no recording running.')));
  },
  show() {
    this.renderStatus();
    if (conn.open) this.load(false).catch((e) => toastError(e, 'Recordings'));
  },

  renderStatus() {
    const s = store.state;
    if (!s) return;
    const rec = !!s.recording;
    let text;
    if (this.pending) text = this.pending;
    else if (rec) text = 'Recording ' + (s.recordingName || '(opening the file)') + ', ' + fmtDur((s.recordingElapsedMs || 0) + (s.at ? Date.now() - s.at : 0)) + (s.recordingDropped ? ', ' + s.recordingDropped + ' rows lost (card too slow)' : '');
    else if (s.recordingName) text = 'Saving ' + s.recordingName + '...';
    else if (s.sdCard === false) text = 'No SD card. The card is only read at power-on.';
    else text = 'Not recording.';
    setText(this.status, text);
    this.startBtn.hidden = rec;
    this.stopBtn.hidden = !rec;
    for (const b of this.marks.children) b.disabled = !rec;
  },
  async start() {
    this.pending = 'Starting...';
    this.renderStatus();
    try {
      const r = await conn.request('recordingStart', {}, { timeout: 6000 });
      toast(r.starting ? 'Recording started; the card is still opening the file.' : 'Recording ' + (r.name || ''), 'ok');
    } finally {
      this.pending = null;
      await refreshState();
    }
  },
  async stop() {
    this.pending = 'Stopping...';
    this.renderStatus();
    try {
      const r = await conn.request('recordingStop', {}, { timeout: 6000 });
      if (r.saving) toast('Stopped. The card is still saving ' + (r.name || 'the file') + '.');
      else toast('Saved ' + (r.name || '') + (r.dropped ? ', ' + r.dropped + ' rows lost (card too slow)' : '') + '.', r.dropped ? 'warn' : 'ok');
    } finally {
      this.pending = null;
      await refreshState();
      await this.load(false);
    }
  },
  async mark(i) {
    const r = await conn.request('mark', { id: i });
    if (!onPage('recordings')) return;
    toast(r.recording ? 'Mark ' + i + ' written.' : 'No recording running: mark not written.', r.recording ? 'ok' : 'warn');
  },

  // ---- list ----
  async load(more) {
    const offset = more && this.next ? this.next : 0;
    const r = await conn.request('logList', { offset });
    this.logs = more ? (this.logs || []).concat(r.logs || []) : r.logs || [];
    this.next = r.next;
    this.more.hidden = r.next == null;
    this.renderList();
  },
  renderList() {
    const logs = this.logs || [];
    if (!logs.length) {
      clear(this.list, h('p.muted', { text: 'No recordings on the card.' }));
      return;
    }
    const busyJob = !!this.job;
    clear(this.list, h('table', null,
      h('thead', null, h('tr', null, h('th', { text: 'Name' }), h('th.num', { text: 'Size' }), h('th'))),
      h('tbody', null, logs.map((l) => h('tr', null,
        h('td', null, l.name, l.recording ? h('span.badge', { text: 'being written' }) : null),
        h('td.num', { text: fmtBytes(l.size) }),
        h('td.actions', null,
          h('button.small', { type: 'button', text: 'Download', disabled: busyJob || l.recording, onclick: () => this.download(l, false) }), ' ',
          h('button.small', { type: 'button', text: 'Chart', disabled: busyJob || l.recording, onclick: () => this.download(l, true) })))))));
  },

  // ---- download ----
  async download(l, chart) {
    if (this.job) return;
    const job = (this.job = { name: l.name, size: l.size, offset: 0, parts: [], crc: 0, cancelled: false, t0: performance.now() });
    this.renderList();
    const bar = h('progress', { max: l.size || 1, value: 0 });
    const line = h('p.small');
    const cancel = h('button', { type: 'button', text: 'Cancel', onclick: () => {
      job.cancelled = true;
    } });
    this.jobCard.hidden = false;
    clear(this.jobCard, h('h2', { text: (chart ? 'Reading ' : 'Downloading ') + l.name }), bar, line, cancel);
    const progress = () => {
      bar.max = job.size || 1;
      bar.value = job.offset;
      const s = (performance.now() - job.t0) / 1000;
      setText(line, fmtBytes(job.offset) + ' of ' + fmtBytes(job.size) + (s > 1 ? ', ' + fmtBytes(Math.round(job.offset / s)) + '/s' : '') + (job.retries ? ', ' + job.retries + ' pieces read again' : ''));
    };
    try {
      await fetchLog(job, progress);
      const crcText = 'CRC-32 ' + hex8(job.crc) + ', every piece checked';
      if (chart) {
        this.showChart(job);
        clear(this.jobCard, h('p', { text: 'Read ' + l.name + ': ' + fmtBytes(job.offset) + ', ' + crcText + '.' }),
          h('button', { type: 'button', text: 'Save the file', onclick: () => saveFile(job.name, job.parts, 'text/csv') }));
      } else {
        saveFile(job.name, job.parts, 'text/csv');
        clear(this.jobCard, h('p', { text: 'Downloaded ' + l.name + ': ' + fmtBytes(job.offset) + ', ' + crcText + '.' }));
      }
    } catch (e) {
      clear(this.jobCard, h('p.danger-text', { text: (e.code === 'cancelled' ? 'Cancelled: ' : 'Download failed: ') + l.name + '. ' + (e.code === 'cancelled' ? '' : e.message) }));
    } finally {
      this.job = null;
      this.renderList();
    }
  },

  // ---- quick chart from the CSV ----
  showChart(job) {
    const text = new TextDecoder().decode(concatBytes(job.parts));
    const lines = text.split('\n');
    const head = (lines[0] || '').trim().split(',');
    const col = (n) => head.indexOf(n);
    const ci = { t: col('millis'), a: col('arousal'), l: col('sensitivity_threshold'), p: col('pressure'), m: col('motor_speed'), e: col('events') };
    const d = { t: [], arousal: [], limit: [], pressure: [], motor: [] };
    const marks = [];
    let denials = 0;
    let amax = 0;
    for (let i = 1; i < lines.length; i++) {
      const c = lines[i].split(',');
      if (c.length < head.length - 1) continue;
      const t = Number(c[ci.t]);
      if (!Number.isFinite(t)) continue;
      d.t.push(t);
      d.arousal.push(Number(c[ci.a]) || 0);
      d.limit.push(Number(c[ci.l]) || 0);
      d.pressure.push(Number(c[ci.p]) || 0);
      d.motor.push(Number(c[ci.m]) || 0);
      amax = Math.max(amax, d.arousal[d.arousal.length - 1]);
      const ev = ci.e >= 0 ? (c[ci.e] || '').trim() : '';
      if (ev) {
        for (const name of ev.split('|')) {
          if (name === 'denial') denials++;
          const m = name === 'denial' ? 'D' : name === 'orgasm' ? 'O' : name === 'edge' ? 'E' : name.startsWith('mark') ? 'M' + name.slice(4) : '';
          if (m) marks.push({ t, label: m });
        }
      }
    }
    this.chartCard.hidden = false;
    if (d.t.length < 2) {
      clear(this.chartCard, h('h2', { text: job.name }), h('p.muted', { text: 'No rows to chart.' }));
      return;
    }
    const canvas = h('canvas.chart.tall', { role: 'img', 'aria-label': 'Chart of the recording ' + job.name });
    clear(this.chartCard,
      h('div.row', null, h('h2.grow', { text: job.name }), h('button.small', { type: 'button', text: 'Close', onclick: () => {
        this.chartCard.hidden = true;
      } })),
      h('p.small.muted', { text: d.t.length + ' rows, ' + fmtDur(d.t[d.t.length - 1] - d.t[0]) + ', ' + denials + ' denials, highest arousal ' + amax + '. D denial, O orgasm, E edge, M mark.' }),
      canvas);
    const draw = () => drawChart(canvas, d, d.t[0], d.t[d.t.length - 1], marks, clockLabels);
    requestAnimationFrame(draw);
    if (window.ResizeObserver) new ResizeObserver(draw).observe(canvas);
    this.chartCard.scrollIntoView({ block: 'start', behavior: 'smooth' });
  },
};

function concatBytes(parts) {
  let n = 0;
  for (const p of parts) n += p.length;
  const out = new Uint8Array(n);
  let o = 0;
  for (const p of parts) {
    out.set(p, o);
    o += p.length;
  }
  return out;
}

/*
 * Reads a recording into job.parts, one logGet at a time (never more than one request waiting, so
 * a STOP is never queued behind a download). Each piece is checked against its CRC-32 and read
 * again if it does not match. A dropped connection or a missing answer waits for the connection
 * and goes on from the same offset: each logGet stands alone on the device.
 */
async function fetchLog(job, progress) {
  job.retries = 0;
  let fails = 0;
  for (;;) {
    if (job.cancelled) throw new DeviceError('cancelled');
    let r;
    try {
      r = await conn.request('logGet', { name: job.name, offset: job.offset, length: LOG_PIECE }, { timeout: 6000 });
    } catch (e) {
      if (e.code === 'bad_offset' && job.offset === 0 && e.reply && e.reply.size === 0) return;
      const transient = e.code === 'disconnected' || e.code === 'no_answer' || e.code === 'no_memory';
      if (!transient || ++fails > 10) throw e;
      job.retries++;
      progress();
      for (let i = 0; i < 240 && !conn.open && !job.cancelled; i++) await sleep(250);
      await sleep(300);
      continue;
    }
    const bytes = b64decode(r.data || '');
    if (r.offset !== job.offset || bytes.length !== r.length || crc32(bytes) !== r.crc32 >>> 0) {
      if (++fails > 10) throw new DeviceError('crc_mismatch');
      job.retries++;
      continue;
    }
    fails = 0;
    job.parts.push(bytes);
    job.crc = crc32(bytes, job.crc);
    job.offset = r.next;
    job.size = r.size;
    progress();
    if (r.eof || job.offset >= r.size || !bytes.length) return;
  }
}

pages.push(pageRecordings);
