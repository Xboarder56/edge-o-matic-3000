// page_live.js: arousal against the limit, motor, mode, denials, detection, and the chart.

const DETECT_NAMES = { IDLE: 'Resting', SUSTAINED: 'Clench', RHYTHMIC: 'Rhythm', DETECTED: 'Orgasm reported' };

const EVENT_TEXT = {
  orgasm_denial: (e) => 'Denial' + (e.reason === 'earlyStop' ? ' (early stop)' : '') + ' at arousal ' + e.value,
  orgasm_permit: (e) => 'Permit at arousal ' + e.value,
  edge_start: (e) => 'Clench started (edge) at arousal ' + e.value,
  orgasm_start: (e) => 'Orgasm detected at arousal ' + e.value,
  mode_set: (e) => 'Mode: ' + modeName(e.runMode || ['MANUAL_CONTROL', 'AUTOMAITC_CONTROL', 'PLUGIN_CONTROL'][e.value]),
  lock_changed: (e) => (e.locked || e.value ? 'Device buttons locked' + (e.reason ? ': ' + e.reason : '') : 'Device buttons unlocked'),
  config_changed: () => 'Settings changed',
  mark: (e) => 'Mark ' + e.value + (e.recording ? '' : ' (no recording running)'),
  plugin_installed: (e) => 'Plugin installed: ' + (e.plugin || '') + (e.version ? ' ' + e.version : ''),
  device_connect: (e) => 'Accessory connected: ' + (e.device || ''),
  device_disconnect: (e) => 'Accessory disconnected: ' + (e.device || ''),
};

const EVENT_MARK = { orgasm_denial: 'D', orgasm_start: 'O', edge_start: 'E' };

function eventText(e) {
  const f = EVENT_TEXT[e.name];
  return f ? f(e) : String(e.name);
}

const pageLive = {
  id: 'live',
  title: 'Live',
  icon: 'live',
  build(fs) {
    const v = (this.v = {});
    const stat = (k, label) => h('div.card.stat', null, h('div.stat-l', { text: label }), (v[k] = h('div.stat-v', { text: '-' })), (v[k + 'S'] = h('div.stat-s')));
    const choose = (opts, cur, on) => h('select', { onchange: (e) => on(Number(e.target.value)), 'aria-label': opts.label },
      opts.map((o) => h('option', { value: o[0], text: o[1], selected: o[0] === cur })));
    const win = [[15000, '15 s'], [30000, '30 s'], [60000, '60 s']];
    win.label = 'Chart time span';
    const rates = [[5, '5 Hz'], [10, '10 Hz'], [20, '20 Hz'], [30, '30 Hz']];
    rates.label = 'Readings per second';
    this.meter = h('div.meter-fill');
    this.canvas = h('canvas.chart', { role: 'img', 'aria-label': 'Chart of arousal, the limit, pressure and motor speed' });
    this.chart = new LiveChart(this.canvas);
    this.events = h('ul.events');
    this.note = h('p.small.muted');
    this.rateSel = choose(rates, readingsHz(), (x) => setReadingsHz(x, true));
    const key = (c, t) => h('span', null, h('i', { style: 'background:var(' + c + ')' }), t);
    add(fs,
      h('div.card.hero', null,
        h('div.stat-l', { text: 'Arousal' }),
        h('div.big', null, (v.arousal = h('span', { text: '-' })), h('span.of', null, ' / ', (v.limit = h('span', { text: '-' })), ' limit')),
        h('div.meter', null, this.meter)),
      h('div.grid', null, stat('motor', 'Motor'), stat('mode', 'Mode'), stat('denials', 'Denials'), stat('detect', 'Orgasm detection'), stat('pressure', 'Pressure')),
      h('div.card', null,
        h('div.row', null,
          h('div.legend.grow', null, key('--c-arousal', 'arousal'), key('--c-limit', 'limit'), key('--c-pressure', 'pressure (own scale)'), key('--c-motor', 'motor')),
          choose(win, this.chart.windowMs, (x) => {
            this.chart.windowMs = x;
            store_put('chartWindow', x);
            this.chart.redraw();
          }),
          this.rateSel),
        this.canvas,
        this.note),
      h('div.card', null, h('h2', { text: 'Events' }), this.events));
    store.on('reading', (r) => this.reading(r));
    store.on('event', (e) => this.event(e));
    store.on('state', (s) => this.stateNote(s));
  },
  show() {
    this.chart.visible = true;
    this.chart.redraw();
    this.renderEvents();
  },
  hide() {
    this.chart.visible = false;
  },
  reading(r) {
    const v = this.v;
    const limit = r.threshold != null ? r.threshold : store.config && store.config.sensitivity_threshold;
    setText(v.arousal, r.arousal);
    setText(v.limit, limit != null ? limit : '-');
    const pct = limit ? Math.min(100, (r.arousal / limit) * 100) : 0;
    this.meter.style.width = pct.toFixed(1) + '%';
    this.meter.classList.toggle('over', !!limit && r.arousal >= limit);
    setText(v.motor, r.motor);
    setText(v.motorS, Math.round((r.motor / 255) * 100) + '% of full speed');
    setText(v.mode, modeName(r.runMode));
    let ctl = '';
    if (r.runMode === 'AUTOMAITC_CONTROL') {
      ctl = r.ctl === 'cooldown' ? 'cooldown, ' + fmtMs(r.ctlLeftMs) + ' left' : r.ctl === 'resuming' ? 'resuming' : 'running';
    }
    setText(v.modeS, ctl);
    setText(v.denials, r.denials);
    const armed = store.config ? store.config.od_detection_armed !== false : true;
    setText(v.detect, DETECT_NAMES[r.detectState] || r.detectState || '-');
    let ds = '';
    if (r.detectState === 'SUSTAINED') ds = 'clench ' + fmtMs(r.detectSustainedMs);
    else if (r.detectState === 'RHYTHMIC') ds = r.detectPeakCount + ' peaks, ' + fmtMs(r.detectLastIntervalMs) + ' apart';
    else if (r.detectState === 'DETECTED') ds = 'by ' + (r.detectMode === 'R' ? 'rhythm' : 'long clench');
    if (!armed) ds = (ds ? ds + '; ' : '') + 'not armed (no reports)';
    setText(v.detectS, ds);
    setText(v.pressure, r.pressure);
    setText(v.pressureS, 'average ' + r.pavg + ', rest ' + r.detectBaseline);
    this.chart.push(r);
  },
  event(e) {
    const m = e.name === 'mark' ? 'M' + e.value : EVENT_MARK[e.name];
    if (m && typeof e.millis === 'number') this.chart.mark(e.millis, m);
    if (onPage('live')) this.renderEvents();
  },
  renderEvents() {
    const list = store.events.slice(0, 12).map((e) => {
      const d = new Date(e.at);
      return h('li', null, h('span.muted', { text: pad2(d.getHours()) + ':' + pad2(d.getMinutes()) + ':' + pad2(d.getSeconds()) + '  ' }), eventText(e));
    });
    clear(this.events, list.length ? list : h('li.muted', { text: 'None yet.' }));
  },
  stateNote(s) {
    const parts = [];
    if (s.readingsDropped) parts.push(s.readingsDropped + ' readings dropped on this connection (the network was behind)');
    if (s.clients > 2) parts.push(s.clients + ' connections open; the device has four');
    setText(this.note, parts.join('. '));
  },
};

pages.push(pageLive);
