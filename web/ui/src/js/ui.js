// ui.js: the frame around the pages: navigation, connection state, banners, toasts, dialogs, and
// the STOP button.

const pages = [];
let currentPage = null;

function toast(text, kind, ms) {
  const box = $('#toasts');
  const el = h('div.toast' + (kind ? '.' + kind : ''), { role: kind === 'error' ? 'alert' : 'status', text });
  box.appendChild(el);
  while (box.children.length > 4) box.firstChild.remove();
  el.addEventListener('click', () => el.remove());
  setTimeout(() => el.remove(), ms || (kind === 'error' ? 9000 : 4000));
}

function toastError(e, what) {
  toast((what ? what + ': ' : '') + (e && e.message ? e.message : String(e)), 'error');
}

/*
 * A dialog that does not block the page, unlike confirm(): readings, STOP and its repeats keep
 * working while it is open (the STOP bar stays above it). Resolves with the value of the button
 * pressed, or null (Escape, or a tap outside).
 */
function dialog(title, body, buttons) {
  return new Promise((resolve) => {
    let back = null;
    const onKey = (e) => {
      if (e.key === 'Escape') close(null);
    };
    const close = (v) => {
      if (!back) return;
      back.remove();
      back = null;
      document.removeEventListener('keydown', onKey);
      resolve(v);
    };
    const box = h('div.modal', { role: 'dialog', 'aria-modal': 'true', 'aria-label': title },
      h('h2', { text: title }),
      typeof body === 'string' ? h('p', { text: body }) : body,
      h('div.actions', null, buttons.map((b) => h('button' + (b.kind ? '.' + b.kind : ''), { type: 'button', text: b.label, onclick: () => close(b.value) }))));
    back = h('div.modal-back', { onclick: (e) => e.target === back && close(null) }, box);
    $('#modal-root').appendChild(back);
    document.addEventListener('keydown', onKey);
    const last = box.querySelector('.actions button:last-child');
    if (last) last.focus();
  });
}

function confirmDialog(title, body, okLabel, danger) {
  return dialog(title, body, [
    { label: 'Cancel', value: false },
    { label: okLabel || 'OK', value: true, kind: danger ? 'danger' : 'primary' },
  ]).then((v) => v === true);
}

// Runs fn with the button disabled, and shows its error.
async function busy(btn, fn, what) {
  if (btn.dataset.busy) return undefined;
  btn.dataset.busy = '1';
  btn.disabled = true;
  try {
    return await fn();
  } catch (e) {
    toastError(e, what);
    return undefined;
  } finally {
    delete btn.dataset.busy;
    btn.disabled = false;
  }
}

// ---- pages and navigation ----

function buildPages() {
  for (const p of pages) {
    p.fs = h('fieldset');
    p.free = h('div');
    p.section = h('section.page', { id: 'p-' + p.id, hidden: true, 'aria-label': p.title }, p.fs, p.free);
    $('#main').appendChild(p.section);
    p.build(p.fs, p.free);
    for (const nav of ['#nav-top', '#nav-bottom']) {
      $(nav).appendChild(h('a', { href: '#' + p.id, 'data-page': p.id }, icon(p.icon), h('span', { text: p.title })));
    }
  }
  window.addEventListener('hashchange', route);
  route();
}

function route() {
  const id = location.hash.slice(1);
  const p = pages.find((q) => q.id === id) || pages[0];
  if (currentPage === p) return;
  if (currentPage) {
    currentPage.section.hidden = true;
    if (currentPage.hide) currentPage.hide();
  }
  currentPage = p;
  p.section.hidden = false;
  for (const a of document.querySelectorAll('.tabs a')) {
    if (a.dataset.page === p.id) a.setAttribute('aria-current', 'page');
    else a.removeAttribute('aria-current');
  }
  document.title = p.title + ' - Edge-o-Matic 3000';
  if (p.show) p.show();
  window.scrollTo(0, 0);
}

const onPage = (id) => !!currentPage && currentPage.id === id && !document.hidden;

// ---- connection state ----

let everConnected = false;

function renderConn() {
  const s = conn.state;
  const pill = $('#conn-pill');
  pill.dataset.state = s;
  let text = 'Connecting';
  if (s === 'open') text = 'Connected';
  else if (s === 'waiting') text = 'Offline, retry in ' + Math.max(0, Math.ceil((conn.retryAt - Date.now()) / 1000)) + ' s';
  else if (s === 'paused') text = 'Paused';
  setText(pill, text);
  pill.title = s === 'open' ? 'Connected to ' + conn.url : 'Tap to connect now';
  for (const p of pages) p.fs.disabled = s !== 'open';
  if (s === 'open') everConnected = true;
  stopCtl.show();
  renderBanners();
}

function renderBanners() {
  const root = clear($('#banners'));
  if (conn.state !== 'open' && everConnected && conn.state !== 'paused') {
    root.appendChild(h('div.banner.danger', { role: 'alert' },
      h('span.grow', { text: 'Not connected. The device carries on as it was: use the STOP button on the device if you need to stop it.' }),
      h('button.small', { type: 'button', text: 'Reconnect now', onclick: () => conn.now() })));
  }
  if (store.restartKeys.length) {
    const names = store.restartKeys.map((k) => (k.startsWith('plugin:') ? 'plugin ' + k.slice(7) : k === '?' ? 'changes' : labelOf(k)));
    root.appendChild(h('div.banner', null,
      h('span.grow', { text: 'Restart needed to apply: ' + names.join(', ') + '.' })));
    root.lastChild.appendChild(h('button.small.primary', { type: 'button', text: 'Restart now', disabled: !conn.open, onclick: (e) => busy(e.target, restartDevice) }));
  }
  if (store.otherTabs) {
    root.appendChild(h('div.banner', null, h('span.grow', { text: 'This page is open in another tab too. Each tab holds one of the device\'s four connections: close the ones you do not need.' })));
  }
}

function renderStatusPills() {
  const s = store.state;
  const rec = $('#rec-pill');
  const recording = s && s.recording;
  rec.hidden = !recording;
  if (recording) setText(rec, 'REC ' + (s.recordingElapsedMs != null ? fmtDur(s.recordingElapsedMs + (Date.now() - s.at)) : ''));
  const lock = $('#lock-pill');
  const locked = s && s.lock && s.lock.locked;
  lock.hidden = !locked;
  if (locked) {
    clear(lock, icon('lock'), 'Buttons locked');
    lock.title = 'The device buttons and knob are locked' + (s.lock.reason ? ': ' + s.lock.reason : '') + '. Unlock on the Control page.';
  }
}

// ---- STOP ----
//
// Firmware with the "stop" feature (info.features) gets {"stop": true}: manual mode and motor 0
// at once, carried out again by the device's control loop, and held there: no automatic-mode step
// and no plugin can start the motor again until the user does something (a button or the knob on
// the device, Automatic, or a speed). Older firmware gets {"setMotor": 0}, the same as the
// device's own STOP button; there an automatic-mode step already under way can still set a speed
// just after it, and a plugin can take the motor back. Before the page knows which (just
// connected), it sends both in one frame; older firmware answers "stop" with unknown_command.
//
// Either way it is sent straight away (it never waits behind another request of this page). With
// "stop", it is sent again (after 150 and 500 ms) only if the device has not yet replied with the
// hold set; once it has, the hold redoes the stop on every control pass. With setMotor 0 it is
// always sent twice more. Never again once the user has set the motor or mode. The readings
// then confirm it (manual mode, motor 0, and with "stop" the hold); if they do not, the button
// says so. If the device reports that the hold was ended after this stop (a button or the knob on
// the device, or another page), that was someone's choice: nothing more is sent, whatever the
// motor does. doc/WebUI.md, "STOP".

function stopFrame() {
  const f = store.info && store.info.features;
  if (!f) return { setMotor: 0, stop: true };
  return f.includes('stop') ? { stop: true } : { setMotor: 0 };
}

const stopCtl = {
  at: 0,
  userAt: 0,
  state: '',
  held: false, // this STOP used the "stop" command
  // Device time (millis) by which this stop held: the reply's, or failing that the first reading
  // that showed the hold. A reading made after it without the hold means the hold was ended.
  heldAt: null,
  released: false, // the device reported the hold ended after this stop
  confirmed: false, // this STOP's own reply came back with the hold set: no resends needed
  press() {
    const t = performance.now();
    this.at = t;
    this.heldAt = null;
    this.released = false;
    this.confirmed = false;
    store.emit('stop');
    const frame = stopFrame();
    this.held = 'stop' in frame && !('setMotor' in frame);
    let sent = false;
    try {
      sent = conn.send(frame);
    } catch (e) {
      sent = false;
    }
    if (!sent) {
      toast('Not connected: nothing was sent. Use the STOP button on the device.', 'error');
      conn.now();
      return;
    }
    this.show('sent');
    for (const ms of [150, 500]) {
      setTimeout(() => {
        // With "stop", only while no reply has come back (a slow server): once the device has
        // the hold, it redoes the stop on every control pass, and a resend could only re-stop
        // someone who has since ended the hold. With setMotor 0 (older firmware) as before.
        if (this.at === t && this.userAt < t && !this.released && !(this.held && this.confirmed)) this.resend();
      }, ms);
    }
    setTimeout(() => this.verify(t, 0), 900);
  },
  resend() {
    try {
      conn.send(stopFrame());
    } catch (e) {
      // not connected: verify() reports it
    }
  },
  // What the device says about the hold (the stop's reply, a reading, getState), for the STOP
  // pressed last. Readings already on their way when the stop arrived lack the hold, so only one
  // made after the hold was seen (its millis) counts as the hold ended.
  observe(r) {
    if (!this.at || !r || typeof r.stopLatched !== 'boolean') return;
    const ms = typeof r.millis === 'number' ? r.millis : null;
    if (r.stopLatched) {
      if (this.heldAt == null && ms != null) this.heldAt = ms;
    } else if (this.heldAt != null && ms != null && ms > this.heldAt && !this.released) {
      this.released = true;
      if (this.state === 'sent' || this.state === 'stopped') this.show('ended');
    }
  },
  // The device's answer to "stop" (sent without a nonce, so it is not a request's reply). Only
  // while this page's STOP is under way: a resend's reply must not move heldAt.
  replied(r) {
    if (!r || this.state === '' || this.released) return;
    if (r.stopLatched === true && this.heldAt == null && typeof r.millis === 'number') this.heldAt = r.millis;
    if (r.stopLatched === true) this.confirmed = true;
    if (this.state === 'sent' && r.stopLatched === true && isManualStopped({ runMode: r.mode, motor: r.motor })) this.show('stopped');
  },
  async verify(t, tries) {
    if (this.at !== t || this.userAt > t) return;
    let r = store.reading;
    let ok = null;
    if (!this.released && !(r && r.at > t + 200)) {
      try {
        r = await conn.request('getState', {}, { timeout: 3000 });
        ingestState(r);
        this.observe(r);
      } catch (e) {
        r = null;
      }
    }
    if (this.at !== t || this.userAt > t) return;
    if (this.released) {
      // Someone ended the hold after this stop: their choice stands, whatever the motor does now.
      this.show('ended');
      toast('Stopped, then the hold was ended (a button or the knob on the device, or another page): the motor may run again, and plugins may take it.', 'warn', 8000);
      setTimeout(() => this.at === t && this.show(''), 4000);
      return;
    }
    // Stopped: manual and motor 0. With "stop", also held (stopLatched), unless the hold was
    // ended in a way this page could not date (no reading after the stop): stopped, not held.
    const unheld = !!r && this.held && r.stopLatched === false;
    if (r) ok = isManualStopped(r) && (!this.held || r.stopLatched === true || unheld);
    if (ok) {
      this.show('stopped');
      if (unheld) toast('Stopped. The hold has ended (a button or the knob on the device, or another page, was used): plugins may take the motor again.', 'warn', 8000);
      setTimeout(() => this.at === t && this.show(''), 2500);
      return;
    }
    if (ok === false && tries < 2 && !this.released) {
      this.resend();
      setTimeout(() => this.verify(t, tries + 1), 700);
      return;
    }
    this.show('unconfirmed');
    toast(ok === false
      ? 'The device still reports ' + modeName(r.runMode) + ' mode with the motor at ' + r.motor + (r.pluginControl && !this.held ? ' (a plugin has taken control back)' : '') + '. Press STOP again, or the STOP button on the device.'
      : 'The stop could not be confirmed. Check the device, and use its STOP button if needed.', 'error', 12000);
    setTimeout(() => this.at === t && this.show(''), 8000);
  },
  show(st) {
    if (st !== undefined) this.state = st;
    const b = $('#stop');
    if (!conn.open) {
      b.dataset.state = 'offline';
      setText(b, 'Not connected: use the STOP button on the device');
      return;
    }
    const texts = { sent: 'STOPPING', stopped: 'STOPPED', ended: 'STOPPED, HOLD ENDED', unconfirmed: 'NOT CONFIRMED: PRESS AGAIN' };
    b.dataset.state = this.state || 'ready';
    setText(b, texts[this.state] || 'STOP');
  },
};

function bindStop() {
  const b = $('#stop');
  // On pointer down, not on release: no waiting for the finger to lift. A key (Enter, Space)
  // gives a click with detail 0.
  b.addEventListener('pointerdown', (e) => {
    if (e.button === 0 || e.pointerType !== 'mouse') stopCtl.press();
  });
  b.addEventListener('click', (e) => {
    if (e.detail === 0) stopCtl.press();
  });
}
