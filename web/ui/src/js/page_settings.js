// page_settings.js: every setting, built from configSchema, filled from configList, saved with
// configSet (only the changed ones). The Wi-Fi password is never shown: its box starts empty and is
// sent only if something is typed into it.

const pageSettings = {
  id: 'settings',
  title: 'Settings',
  icon: 'settings',
  fields: {},
  build(fs) {
    this.search = h('input.search', { type: 'search', placeholder: 'Find a setting', 'aria-label': 'Find a setting', oninput: () => this.filter() });
    this.body = h('div', null, h('p.muted', { text: 'Waiting for the device...' }));
    add(fs, this.search, this.body);
    store.on('schema', () => this.render());
    store.on('config', (c) => this.fill(c, false));
  },
  show() {
    this.updateBar();
  },
  hide() {
    $('#savebar').hidden = true;
  },
  render() {
    this.fields = {};
    clear(this.body);
    const grouped = new Set();
    const groups = GROUPS.map((g) => {
      for (const k of g.keys) grouped.add(k);
      return { title: g.title, intro: g.intro, keys: g.keys.filter((k) => store.schema[k]) };
    });
    const other = store.schemaOrder.filter((k) => !grouped.has(k));
    if (other.length) groups.push({ title: 'Other', keys: other });
    const open = store_get('openGroups', { Edging: true });
    for (const g of groups) {
      if (!g.keys.length) continue;
      const body = h('div.body', null, g.intro ? h('p.intro', { text: g.intro }) : null);
      for (const k of g.keys) {
        const f = makeField(store.schema[k], () => this.updateBar());
        this.fields[k] = f;
        body.appendChild(f.el);
      }
      const det = h('details.group', { open: !!open[g.title] }, h('summary', { text: g.title }), body);
      det.addEventListener('toggle', () => {
        const o = store_get('openGroups', {});
        o[g.title] = det.open;
        store_put('openGroups', o);
      });
      this.body.appendChild(det);
    }
    if (store.config) this.fill(store.config, true);
    this.filter();
  },
  // all: also over what has been edited (after a save, or on first render).
  fill(c, all) {
    for (const k in this.fields) {
      const f = this.fields[k];
      if (!(k in c) && !f.item.secret) continue;
      if (!all && f.dirty()) f.base = c[k];
      else f.set(c[k]);
    }
    this.updateBar();
  },
  filter() {
    const q = this.search.value.trim().toLowerCase();
    for (const det of this.body.querySelectorAll('details.group')) {
      let any = false;
      for (const el of det.querySelectorAll('.field')) {
        const k = el.dataset.key;
        const hit = !q || k.includes(q) || labelOf(k).toLowerCase().includes(q);
        el.hidden = !hit;
        any = any || hit;
      }
      det.hidden = !any;
      if (q && any) det.open = true;
    }
  },
  dirty() {
    return Object.values(this.fields).filter((f) => f.dirty());
  },
  updateBar() {
    const d = this.dirty();
    for (const k in this.fields) this.fields[k].el.classList.toggle('dirty', this.fields[k].dirty());
    const bar = $('#savebar');
    bar.hidden = !d.length || !onPage('settings');
    if (bar.hidden) return;
    clear(bar,
      h('span.grow', { text: d.length + (d.length === 1 ? ' unsaved change' : ' unsaved changes') }),
      h('button', { type: 'button', text: 'Discard', onclick: () => this.discard() }),
      h('button.primary', { type: 'button', text: 'Save', disabled: !conn.open, onclick: (e) => busy(e.currentTarget, () => this.save(), 'Not saved') }));
  },
  discard() {
    for (const f of this.dirty()) f.set(f.base);
    this.updateBar();
  },
  async save() {
    const d = this.dirty();
    const out = {};
    for (const f of d) {
      if (!f.valid()) {
        f.el.scrollIntoView({ block: 'center' });
        f.input.focus();
        throw new Error(labelOf(f.key) + ' needs a whole number.');
      }
      out[f.key] = f.get();
    }
    if (!d.length) return;
    const r = await conn.request('configSet', out);
    if (r.restartNeeded) markRestart(r.restartKeys || d.filter((f) => f.item.restart).map((f) => f.key));
    const c = await conn.request('configList');
    ingestConfig(c);
    this.fill(store.config, true);
    const fixed = d.filter((f) => !f.item.secret && f.key in store.config && store.config[f.key] !== out[f.key]);
    if (fixed.length) {
      toast('Saved. The device kept its limits for: ' + fixed.map((f) => labelOf(f.key) + ' = ' + valueText(f.item, store.config[f.key])).join(', '), 'warn', 10000);
    } else {
      toast('Saved.' + (r.restartNeeded ? ' Some changes take effect after a restart.' : ''), 'ok');
    }
    // Some limits depend on other settings (Motor Min Speed and Motor Max Speed): read them again.
    refreshSchemaLimits();
  },
};

pages.push(pageSettings);
