// app.js: start-up; the sync after every connect; polling; a hidden tab; other tabs; restart.

const conn = new Conn(wsUrl());

let readingsRate = store_get('hz', 10);
let dropBase = null;
let lastPoll = 0;
let hiddenTimer = 0;

function readingsHz() {
  return readingsRate;
}

// Readings: 10 a second by default. More only by choice, and back to 10 if the device drops some.
function setReadingsHz(hz, byUser) {
  readingsRate = hz;
  store_put('hz', hz);
  if (byUser) dropBase = null;
  if (pageLive.rateSel) pageLive.rateSel.value = String(hz);
  subscribe();
}

function subscribe() {
  if (!conn.open) return Promise.resolve();
  if (document.hidden) {
    conn.send({ streamReadings: false });
    return Promise.resolve();
  }
  return conn.request('streamReadings', { hz: readingsRate }, { timeout: 4000 }).catch((e) => toastError(e, 'Readings'));
}

async function refreshState() {
  if (!conn.open) return null;
  try {
    const s = await conn.request('getState', {}, { timeout: 5000 });
    ingestState(s);
    renderStatusPills();
    return s;
  } catch (e) {
    return null;
  }
}

async function refreshConfig() {
  ingestConfig(await conn.request('configList'));
}

// ---- settings schema: read once per firmware version (kept for the browser session) ----

function setSchema(items) {
  const by = {};
  for (const it of items) {
    by[it.key] = it;
    if (it.secret) SECRET_KEYS.add(it.key);
  }
  store.schemaOrder = items.map((it) => it.key);
  store.set('schema', by);
}

async function readSchema(help) {
  let items = [];
  let offset = 0;
  for (let i = 0; i < 20; i++) {
    const r = await conn.request('configSchema', { offset, help }, { timeout: 8000 });
    items = items.concat(r.items || []);
    if (r.next == null || r.next <= offset) break;
    offset = r.next;
  }
  return items;
}

async function loadSchema() {
  const key = 'eom.schema.' + store.info.fwVersion;
  let items = null;
  try {
    items = JSON.parse(sessionStorage.getItem(key) || 'null');
  } catch (e) {
    items = null;
  }
  const cached = Array.isArray(items);
  if (!cached) {
    items = await readSchema(true);
    try {
      sessionStorage.setItem(key, JSON.stringify(items));
    } catch (e) {
      // not kept: read again next time
    }
  }
  setSchema(items);
  return cached;
}

// Limits that depend on other settings (Motor Min Speed and Motor Max Speed, the rhythm interval).
async function refreshSchemaLimits() {
  try {
    const items = await readSchema(false);
    for (const it of items) {
      const old = store.schema && store.schema[it.key];
      if (!old) continue;
      for (const k of ['min', 'max', 'minNonZero']) {
        if (it[k] === undefined) delete old[k];
        else old[k] = it[k];
      }
    }
    const fields = Object.values(pageSettings.fields).concat(Object.values(pageControl.qf || {}));
    for (const f of fields) {
      if (!f.input || f.item.type !== 'int') continue;
      for (const k of ['min', 'max']) {
        if (f.item[k] == null) f.input.removeAttribute(k);
        else f.input.setAttribute(k, f.item[k]);
      }
      const hint = rangeHint(f.item);
      if (f.keyEl) setText(f.keyEl, f.key + (hint ? ' - ' + hint : ''));
    }
    sessionStorage.setItem('eom.schema.' + store.info.fwVersion, JSON.stringify(store.schemaOrder.map((k) => store.schema[k])));
  } catch (e) {
    // the old limits stay; the device corrects a value outside the new ones
  }
}

// ---- after every connect: read everything again ----

async function onOpen() {
  dropBase = null;
  try {
    const info = await conn.request('info', {}, { timeout: 5000 });
    store.set('info', info);
    conn.maxFrame = info.maxFrame || 4096;
    const f = info.features || [];
    if (!f.includes('getState') || !f.includes('configSchema')) toast('This firmware is older than this page: some parts will not work.', 'warn', 10000);
    await subscribe();
    await conn.request('streamEvents', {}, { timeout: 4000 }).catch(() => undefined);
    await refreshState();
    await refreshConfig();
    // Some limits follow other settings (Motor Min Speed up to Motor Max Speed): a schema kept
    // from before gets them afresh.
    let fresh = false;
    if (!store.schema || store.schemaFw !== info.fwVersion) {
      fresh = !(await loadSchema());
      store.schemaFw = info.fwVersion;
    }
    if (!fresh) await refreshSchemaLimits();
    if (currentPage && currentPage.show) currentPage.show();
  } catch (e) {
    if (e.code !== 'disconnected') toastError(e, 'Reading the device');
  }
}

async function restartDevice() {
  const net = store.restartKeys.some((k) => /^(wifi_|hostname|websocket_port|use_ssl|ssl_|mdns)/.test(k));
  const ok = await confirmDialog('Restart the device?',
    'The connection drops for 10 to 20 seconds; this page connects again by itself. A recording that is running is stopped and saved first.' +
    (net ? ' Network settings have changed: the device may come back at another address, where this page cannot find it.' : ''),
    'Restart', true);
  if (!ok) return;
  try {
    const r = await conn.request('restart', {}, { timeout: 5000 });
    toast('Restarting' + (r.recording ? ': the recording is saved first' : '') + '. This page connects again when the device is back.', 'ok', 9000);
  } catch (e) {
    if (e.code === 'session_active') {
      await dialog('Not restarted', 'The device does not restart while a session runs (automatic or plugin mode, or the motor on). Press STOP, or switch to Manual with the motor off, then restart.',
        [{ label: 'OK', value: true, kind: 'primary' }]);
      return;
    }
    // Firmware before 2.1.1-dev.15 restarts at once without a reply.
    if (e.code === 'disconnected' || e.code === 'no_answer') {
      toast('Restarting. This page connects again when the device is back.', 'ok');
      return;
    }
    throw e;
  }
}

// ---- other tabs of this page: each holds a connection, and the device has four ----

const tabs = {
  id: Math.random().toString(36).slice(2),
  peers: new Map(),
  init() {
    if (!window.BroadcastChannel) return;
    this.ch = new BroadcastChannel('eom-ui');
    this.ch.onmessage = (e) => {
      const m = e.data || {};
      if (!m.id || m.id === this.id) return;
      if (m.bye) this.peers.delete(m.id);
      else {
        this.peers.set(m.id, Date.now());
        if (m.hello) this.announce(false);
      }
      this.update();
    };
    this.announce(true);
    setInterval(() => {
      this.announce(false);
      this.update();
    }, 10000);
    window.addEventListener('pagehide', () => this.ch.postMessage({ id: this.id, bye: true }));
  },
  // Only a tab that holds a connection says so.
  announce(hello) {
    if (this.ch && conn.state !== 'paused') this.ch.postMessage({ id: this.id, hello });
  },
  update() {
    const now = Date.now();
    for (const [k, t] of this.peers) if (now - t > 25000) this.peers.delete(k);
    const other = this.peers.size > 0;
    if (other !== !!store.otherTabs) {
      store.otherTabs = other;
      renderBanners();
    }
  },
};

// A hidden tab stops its readings at once, and gives its connection back after two minutes (20 s
// if this page is open in another tab), unless a download or an upload is running.
function pauseIfIdle() {
  if (!document.hidden) return;
  if (pageRecordings.job || pagePlugins.uploading) {
    hiddenTimer = setTimeout(pauseIfIdle, 30000);
    return;
  }
  conn.pause();
}

function onVisibility() {
  clearTimeout(hiddenTimer);
  if (document.hidden) {
    if (conn.open) conn.send({ streamReadings: false });
    hiddenTimer = setTimeout(pauseIfIdle, store.otherTabs ? 20000 : 120000);
    return;
  }
  conn.lastMsgAt = Date.now();
  if (conn.open) {
    subscribe();
    refreshState();
    refreshConfig().catch(() => undefined);
  } else {
    conn.now();
  }
  tabs.announce(false);
}

function tick() {
  if (conn.state === 'waiting') renderConn();
  renderStatusPills();
  if (onPage('recordings')) pageRecordings.renderStatus();
  if (!conn.open || document.hidden) return;
  const now = Date.now();
  // A connection with no message for 9 s (readings, or this poll's replies) has gone without a
  // close, as when Wi-Fi drops: give it up and connect again.
  if (now - conn.lastMsgAt > 9000) {
    conn.restart();
    return;
  }
  const every = onPage('device') || onPage('recordings') ? 2000 : 5000;
  if (now - lastPoll >= every) {
    lastPoll = now;
    refreshState();
  }
}

function init() {
  restartLoad();
  buildPages();
  bindStop();
  conn.on('state', renderConn);
  conn.on('open', onOpen);
  conn.on('readings', (r) => {
    ingestReading(r);
    stopCtl.observe(r);
  });
  conn.on('configList', ingestConfig);
  conn.on('event', ingestEvent);
  conn.on('deviceError', (e) => toastError(e));
  conn.on('stop', (r) => stopCtl.replied(r));
  store.on('restartKeys', renderBanners);
  store.on('state', (s) => {
    renderStatusPills();
    if (typeof s.readingsDropped !== 'number') return;
    if (dropBase != null && s.readingsDropped > dropBase && readingsRate > 10) {
      setReadingsHz(10);
      toast('The device dropped readings at the higher rate: back to 10 a second.', 'warn');
    }
    dropBase = s.readingsDropped;
  });
  store.on('deviceRestarted', () => {
    toast('The device has restarted.', 'ok');
    pageLive.chart.reset();
  });
  $('#conn-pill').addEventListener('click', () => conn.now());
  document.addEventListener('visibilitychange', onVisibility);
  setInterval(tick, 1000);
  tabs.init();
  renderConn();
  conn.connect();
}

init();
