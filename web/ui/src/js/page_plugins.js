// page_plugins.js: the plugins loaded, those the start-up guard skipped, installing a plugin file
// (pluginInstall, in pieces) and removing one (pluginRemove). Both take effect at the next restart.

const PLUGIN_NAME = /^[A-Za-z0-9_-]{1,32}$/;
const PLUGIN_MAX = 49152;

const pagePlugins = {
  id: 'plugins',
  title: 'Plugins',
  icon: 'plugins',
  build(fs, free) {
    this.list = h('div', null, h('p.muted', { text: '-' }));
    this.skipped = h('div');
    this.file = h('input', { type: 'file', accept: '.json,application/json', 'aria-label': 'Plugin file' });
    this.upCard = h('div.card', { hidden: true });
    add(fs,
      h('div.card', null,
        h('div.row', null, h('h2.grow', { text: 'Loaded plugins' }), h('button.small', { type: 'button', text: 'Refresh', onclick: (e) => busy(e.currentTarget, () => this.load(), 'Plugins') })),
        this.list, this.skipped),
      h('div.card', null,
        h('h2', { text: 'Install a plugin' }),
        h('p.small.muted', { text: 'A plugin .json file, at most 48 KB. It is put on the SD card and loaded at the next restart. Needs manual mode with the motor off. The device checks only that it can read the file, not what the plugin does.' }),
        h('div.row', null, this.file, h('button.primary', { type: 'button', text: 'Install', onclick: (e) => busy(e.currentTarget, () => this.install(), 'Install') }))));
    add(free, this.upCard);
  },
  show() {
    if (conn.open) this.load().catch((e) => toastError(e, 'Plugins'));
  },
  async load() {
    const r = await conn.request('pluginList');
    this.plugins = r.plugins || [];
    clear(this.list, this.plugins.length
      ? h('div.table-wrap', null, h('table', null,
        h('thead', null, h('tr', null, h('th', { text: 'Plugin' }), h('th', { text: 'Type' }), h('th'))),
        h('tbody', null, this.plugins.map((p) => h('tr', null,
          h('td', null, h('div', { text: p.displayName || p.name }), h('div.small.muted', { text: p.name + (p.description ? ': ' + p.description : '') })),
          h('td', { text: p.type === 'ble_driver' ? 'Bluetooth driver' : p.type || '' }),
          h('td.actions', null, h('button.small.danger', { type: 'button', text: 'Remove', onclick: (e) => busy(e.currentTarget, () => this.remove(p.name), 'Remove') })))))))
      : h('p.muted', { text: 'No plugins loaded.' }));
    const sk = r.skipped || [];
    clear(this.skipped, sk.length ? [
      h('h3', { text: 'Not loaded at this start' }),
      h('ul', null, sk.map((s) => h('li', null, s.path + ': ' + (s.reason === 'crash' ? 'the last start crashed while loading it' : s.reason === 'powerOff' ? 'the last two starts were cut off while loading it' : s.reason) +
        (s.turnedOff ? '. Turned off (renamed to .off).' : '. Could not be renamed; skipped at every start.')))),
      h('p.small.muted', { text: 'To have one back, install it again.' })] : null);
  },
  async remove(name) {
    if (!(await confirmDialog('Remove ' + name + '?', 'Its file is renamed to .off: it is not loaded from the next restart. Nothing is deleted, and its settings stay. It keeps running until the device restarts.', 'Remove', true))) return;
    const r = await conn.request('pluginRemove', { name });
    if (r.restartNeeded) markRestart(['plugin:' + name]);
    toast('Removed ' + name + (r.restartNeeded ? '. It runs until the device restarts.' : '.'), 'ok');
    await this.load();
  },

  async install() {
    const file = this.file.files && this.file.files[0];
    if (!file) throw new Error('Choose a plugin file first.');
    if (file.size > PLUGIN_MAX) throw new DeviceError('too_large', fmtBytes(file.size) + ', the most is ' + fmtBytes(PLUGIN_MAX));
    if (!file.size) throw new Error('The file is empty.');
    const bytes = new Uint8Array(await file.arrayBuffer());
    let doc;
    try {
      doc = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(bytes));
    } catch (e) {
      throw new DeviceError('invalid_json', e.message);
    }
    const name = doc && typeof doc === 'object' && !Array.isArray(doc) ? doc.name : null;
    if (typeof name !== 'string' || !PLUGIN_NAME.test(name)) {
      throw new Error('The file has no valid "name" (1 to 32 letters, digits, - and _).');
    }
    const loaded = (this.plugins || []).some((p) => p.name.toLowerCase() === name.toLowerCase());
    if (loaded && !(await confirmDialog('Replace ' + name + '?', 'A plugin with this name is installed. The new file replaces it at the next restart.', 'Replace'))) return;
    this.uploading = true;
    try {
      await uploadPlugin(name, bytes, this.upCard);
    } finally {
      this.uploading = false;
    }
    markRestart(['plugin:' + name]);
    this.file.value = '';
    await this.load();
  },
};

/*
 * pluginInstall: begin {name, size, crc32}, then the file in pieces of the size the device gives
 * (2048 bytes, base64), one at a time. A bad_offset goes on from the offset the device expects.
 * Anything else that fails ends the upload (and tells the device, if it still has it open).
 */
async function uploadPlugin(name, bytes, card) {
  const bar = h('progress', { max: bytes.length, value: 0 });
  const line = h('p.small');
  let cancelled = false;
  card.hidden = false;
  clear(card, h('h2', { text: 'Installing ' + name }), bar, line, h('button', { type: 'button', text: 'Cancel', onclick: () => {
    cancelled = true;
  } }));
  const crc = crc32(bytes);
  let begun = false;
  try {
    const b = await conn.request('pluginInstall', { name, size: bytes.length, crc32: crc });
    begun = true;
    const chunk = Math.min(b.chunk || 2048, 2048);
    let offset = b.next || 0;
    let bad = 0;
    while (offset < bytes.length) {
      if (cancelled) throw new DeviceError('cancelled');
      const piece = bytes.subarray(offset, offset + chunk);
      let r;
      try {
        r = await conn.request('pluginInstall', { name, offset, data: b64encode(piece) }, { timeout: 10000 });
      } catch (e) {
        if (e.code === 'bad_offset' && e.reply && typeof e.reply.next === 'number' && ++bad < 5) {
          offset = e.reply.next;
          continue;
        }
        throw e;
      }
      offset = r.next;
      bar.value = offset;
      setText(line, fmtBytes(offset) + ' of ' + fmtBytes(bytes.length));
      if (r.installed) {
        begun = false;
        clear(card, h('p.ok-text', { text: 'Installed ' + name + (r.version ? ' ' + r.version : '') + ' at ' + (r.path || '') + (r.replaced ? ' (replaced the old one)' : '') + '. It is loaded at the next restart.' }));
        return r;
      }
    }
    throw new DeviceError('failed', 'the device did not confirm the install');
  } catch (e) {
    if (begun && conn.open) conn.request('pluginInstall', { name, abort: true }).catch(() => undefined);
    clear(card, h('p.danger-text', { text: (e.code === 'cancelled' ? 'Cancelled. ' : 'Not installed: ' + e.message + ' ') + 'The plugin that was installed before (if any) is still in place.' }));
    throw e.code === 'cancelled' ? new Error('Install cancelled.') : e;
  }
}

pages.push(pagePlugins);
