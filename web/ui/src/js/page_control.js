// page_control.js: run mode, motor speed, quick settings, denials, the buttons lock.

const pageControl = {
  id: 'control',
  title: 'Control',
  icon: 'control',
  gen: 0,
  want: null,
  inflight: false,
  lastSent: 0,
  touchedAt: 0,
  build(fs) {
    this.modeBtns = {};
    const modes = [['manual', 'Manual', 'MANUAL_CONTROL'], ['automatic', 'Automatic', 'AUTOMAITC_CONTROL']];
    const seg = h('div.seg', { role: 'group', 'aria-label': 'Run mode' }, modes.map((m) => {
      this.modeBtns[m[2]] = h('button', { type: 'button', text: m[1], 'aria-pressed': 'false', onclick: (e) => busy(e.currentTarget, () => this.setMode(m[0]), 'Mode') });
      return this.modeBtns[m[2]];
    }));
    this.modeNote = h('p.small.muted');
    this.slider = h('input', { type: 'range', min: 0, max: 255, step: 1, value: 0, 'aria-label': 'Motor speed',
      oninput: () => this.motorInput() });
    this.motorVal = h('div.stat-v', { text: '-' });
    this.motorNote = h('p.small.muted');
    this.presets = h('div.row', null, [0, 64, 128, 192, 255].map((v) => h('button.small', { type: 'button', text: v === 0 ? 'Off' : Math.round(v / 2.55) + '%', onclick: () => this.motorPreset(v) })));
    this.quick = h('div', null, h('p.muted', { text: 'Waiting for the device...' }));
    this.denials = h('div.stat-v', { text: '-' });
    this.lock = h('div');
    add(fs,
      h('div.card', null, h('h2', { text: 'Mode' }), seg, this.modeNote),
      h('div.card', null, h('div.row', null, h('h2.grow', { text: 'Motor' }), this.motorVal), this.slider, this.presets, this.motorNote),
      h('div.card', null, h('h2', { text: 'Quick settings' }), h('p.small.muted', { text: 'Applied as soon as you change them. All settings are on the Settings page.' }), this.quick),
      h('div.card', null, h('div.row', null,
        h('div.grow', null, h('div.label', { text: 'Denials' }), this.denials),
        h('button', { type: 'button', text: 'Reset denials', onclick: (e) => busy(e.currentTarget, () => this.resetDenials(), 'Reset denials') }))),
      h('div.card', null, h('h2', { text: 'Device buttons' }), this.lock));
    store.on('reading', (r) => this.reading(r));
    store.on('state', (s) => this.lockState(s));
    store.on('event', (e) => e.name === 'lock_changed' && refreshState());
    store.on('schema', () => this.renderQuick());
    store.on('config', (c) => this.fillQuick(c));
    store.on('stop', () => this.cancelMotor());
  },
  show() {
    if (store.state) this.lockState(store.state);
  },

  // ---- mode and motor ----
  async setMode(arg) {
    stopCtl.userAt = performance.now();
    const r = await conn.request('setMode', arg, { timeout: 4000 });
    toast('Mode: ' + modeName(r.mode));
  },
  reading(r) {
    for (const k in this.modeBtns) this.modeBtns[k].setAttribute('aria-pressed', String(r.runMode === k));
    const manual = r.runMode === 'MANUAL_CONTROL';
    this.slider.disabled = !manual;
    for (const b of this.presets.children) b.disabled = !manual;
    setText(this.modeNote, r.stopLatched
      ? 'Stopped, and held: plugins cannot start the motor until you choose Automatic, set a speed, or use a button or the knob on the device.'
      : r.runMode === 'PLUGIN_CONTROL'
        ? 'A plugin has control of the motor. Manual or STOP takes it back.'
        : manual ? 'Manual keeps the motor at the speed you set. Automatic ramps it and stops it at the limit.'
          : 'Automatic ramps the motor and stops it when arousal reaches the limit. Manual keeps the current speed; STOP stops it.');
    setText(this.motorNote, manual ? '' : 'Switch to Manual to set the speed by hand.');
    const idle = performance.now() - this.touchedAt > 1500 && !this.inflight && this.want == null;
    if (idle) {
      this.slider.value = r.motor;
      setText(this.motorVal, r.motor);
    }
    setText(this.denials, r.denials);
  },
  motorInput() {
    this.touchedAt = performance.now();
    setText(this.motorVal, this.slider.value);
    this.want = Number(this.slider.value);
    this.pump();
  },
  motorPreset(v) {
    this.slider.value = v;
    this.motorInput();
  },
  // At most one setMotor in flight and one every 100 ms; the newest value wins.
  async pump() {
    if (this.inflight || this.want == null) return;
    const wait = 100 - (performance.now() - this.lastSent);
    if (wait > 0) {
      clearTimeout(this.pumpTimer);
      this.pumpTimer = setTimeout(() => this.pump(), wait);
      return;
    }
    const v = this.want;
    const gen = this.gen;
    this.want = null;
    this.inflight = true;
    this.lastSent = performance.now();
    stopCtl.userAt = this.lastSent;
    try {
      await conn.request('setMotor', v, { timeout: 4000 });
    } catch (e) {
      if (gen === this.gen) toastError(e, 'Motor');
    } finally {
      this.inflight = false;
      this.pump();
    }
  },
  // STOP: forget what the slider still wanted to send.
  cancelMotor() {
    this.gen++;
    this.want = null;
    clearTimeout(this.pumpTimer);
    this.touchedAt = 0;
  },

  // ---- quick settings ----
  renderQuick() {
    this.qf = {};
    const list = Object.keys(QUICK).filter((k) => store.schema[k]);
    clear(this.quick, list.map((k) => {
      const f = makeField(store.schema[k], (x) => this.applyQuick(x), { event: 'change', step: QUICK[k] });
      this.qf[k] = f;
      return f.el;
    }));
    if (store.config) this.fillQuick(store.config);
  },
  fillQuick(c) {
    for (const k in this.qf || {}) if (k in c && this.qf[k].input !== document.activeElement) this.qf[k].set(c[k]);
  },
  async applyQuick(f) {
    if (!f.dirty()) return;
    if (!f.valid()) {
      f.set(f.base);
      return;
    }
    const v = f.get();
    try {
      await conn.request('configSet', { [f.key]: v });
      const c = await conn.request('configList');
      ingestConfig(c);
      if (store.config[f.key] !== v) toast(labelOf(f.key) + ': the device set ' + valueText(f.item, store.config[f.key]) + ' (its limits)', 'warn');
      else toast(labelOf(f.key) + ': ' + valueText(f.item, v), 'ok', 2000);
    } catch (e) {
      toastError(e, labelOf(f.key));
      f.set(f.base);
    }
  },

  // ---- denials and lock ----
  async resetDenials() {
    await conn.request('resetDenials');
    toast('Denial count reset.', 'ok');
  },
  lockState(s) {
    const l = s.lock || {};
    clear(this.lock, l.locked
      ? [h('p', { text: 'Locked' + (l.reason ? ': ' + l.reason : '') + '. The buttons and knob do nothing, the STOP button on the device included. This page still works.' }),
        h('button.primary', { type: 'button', text: 'Unlock the buttons', onclick: (e) => busy(e.currentTarget, () => this.unlock(), 'Unlock') })]
      : h('p.muted', { text: 'Unlocked: the buttons and knob work.' }));
  },
  async unlock() {
    await conn.request('setLock', { locked: false });
    await refreshState();
  },
};

pages.push(pageControl);
