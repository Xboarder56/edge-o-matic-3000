// conn.js: the one WebSocket a tab holds to the device (doc/WebUI.md, "Connection").
//
// - Reconnects by itself with a growing, jittered delay (0.5 s to 15 s).
// - request() adds a nonce to object commands and matches the reply by it; bare commands
//   (setMode, setMotor) are matched by name, oldest first. Replies on one connection come back in
//   the order the commands were sent, so a top-level error (no_memory) belongs to the oldest one.
// - When the connection drops, every waiting request fails with "disconnected". Nothing is sent
//   again by itself: a motor or mode command is never replayed after a reconnect.
// - The Wi-Fi password is removed from every configList here, the one place messages come in, so
//   it never reaches the page.

const RETRY_MS = [500, 1000, 2000, 4000, 8000, 15000];
const SECRET_KEYS = new Set(['wifi_key']);

// The page always talks to the device it came from: the WebSocket at the same address.
function wsUrl() {
  // @dev-begin
  // Development builds only (build_page.py --dev; mock_device.py --dev). build_page.py removes
  // this block from the firmware's page and refuses to build one that reads the URL's query.
  if (/^(localhost|127\.0\.0\.1|\[::1\])$/.test(location.hostname)) {
    const q = new URLSearchParams(location.search).get('ws');
    if (q) return q.includes('://') ? q : 'ws://' + q + '/';
  }
  // @dev-end
  return (location.protocol === 'https:' ? 'wss://' : 'ws://') + location.host + '/';
}

function scrubSecrets(msg) {
  const c = msg.configList;
  if (c && typeof c === 'object') for (const k of SECRET_KEYS) delete c[k];
}

class Conn {
  constructor(url) {
    this.url = url;
    this.ws = null;
    this.state = 'idle';
    this.pending = [];
    this.nonce = 0;
    this.subs = {};
    this.attempt = 0;
    this.timer = 0;
    this.retryAt = 0;
    this.paused = false;
    this.lastMsgAt = 0;
    this.maxFrame = 4096;
  }

  on(key, fn) {
    (this.subs[key] = this.subs[key] || []).push(fn);
  }

  emit(key, v) {
    for (const fn of this.subs[key] || []) {
      try {
        fn(v);
      } catch (e) {
        console.error(e);
      }
    }
  }

  get open() {
    return !!this.ws && this.ws.readyState === 1;
  }

  _state(s) {
    this.state = s;
    this.emit('state', s);
  }

  connect() {
    clearTimeout(this.timer);
    if (this.ws || this.paused) return;
    this._state('connecting');
    let ws;
    try {
      ws = new WebSocket(this.url);
    } catch (e) {
      this._retry();
      return;
    }
    this.ws = ws;
    // A connect that hangs (device gone mid-handshake) is given up after 6 s.
    const guard = setTimeout(() => this._drop(ws), 6000);
    ws.onopen = () => {
      clearTimeout(guard);
      this.attempt = 0;
      this.lastMsgAt = Date.now();
      this._state('open');
      this.emit('open');
    };
    ws.onmessage = (ev) => this._message(ev.data);
    ws.onclose = () => {
      clearTimeout(guard);
      this._drop(ws);
    };
  }

  // Forget a socket (closed, timed out or given up) and plan the next attempt.
  _drop(ws) {
    if (ws !== this.ws) return;
    this.ws = null;
    ws.onopen = ws.onmessage = ws.onclose = null;
    try {
      ws.close();
    } catch (e) {
      // already closed
    }
    for (const p of this.pending.slice()) this._settle(p, new DeviceError('disconnected'));
    this.emit('close');
    if (this.paused) this._state('paused');
    else this._retry();
  }

  _retry() {
    const base = RETRY_MS[Math.min(this.attempt, RETRY_MS.length - 1)];
    this.attempt++;
    const wait = Math.round(base * (0.8 + Math.random() * 0.4));
    this.retryAt = Date.now() + wait;
    this._state('waiting');
    clearTimeout(this.timer);
    this.timer = setTimeout(() => this.connect(), wait);
  }

  // Try at once (the connection pill, a STOP while offline, the tab coming back).
  now() {
    this.paused = false;
    if (this.state === 'waiting' || this.state === 'paused' || this.state === 'idle') {
      this.attempt = 0;
      this.connect();
    }
  }

  // Close the connection, as when the tab is long hidden: frees one of the device's sockets.
  pause() {
    this.paused = true;
    clearTimeout(this.timer);
    if (this.ws) this._drop(this.ws);
    else this._state('paused');
  }

  // A connection that has gone quiet (Wi-Fi lost without a close) is dropped and tried again.
  restart() {
    if (this.ws) this._drop(this.ws);
  }

  // Resolves once open (at once if it is), or rejects after ms.
  waitOpen(ms) {
    if (this.open) return Promise.resolve();
    return new Promise((resolve, reject) => {
      const t0 = Date.now();
      const tick = () => {
        if (this.open) resolve();
        else if (Date.now() - t0 > ms) reject(new DeviceError('disconnected'));
        else setTimeout(tick, 250);
      };
      tick();
    });
  }

  // Send one frame as it is, with no reply expected. False if not connected.
  send(obj) {
    if (!this.open) return false;
    const text = JSON.stringify(obj);
    if (text.length > this.maxFrame) throw new DeviceError('frame_too_large');
    try {
      this.ws.send(text);
      return true;
    } catch (e) {
      return false;
    }
  }

  /*
   * One command; resolves with its reply, or rejects with a DeviceError. arg undefined sends {}.
   * An object gets a nonce; any other value (a string, a number) is sent bare.
   */
  request(cmd, arg, opts) {
    return new Promise((resolve, reject) => {
      if (!this.open) {
        reject(new DeviceError('disconnected'));
        return;
      }
      let value = arg === undefined ? {} : arg;
      let nonce = null;
      if (value && typeof value === 'object' && !Array.isArray(value)) {
        nonce = ++this.nonce;
        value = Object.assign({}, value, { nonce });
      }
      const p = { cmd, nonce, resolve, reject };
      p.timer = setTimeout(() => this._settle(p, new DeviceError('no_answer')), (opts && opts.timeout) || 8000);
      this.pending.push(p);
      let sent = false;
      try {
        sent = this.send({ [cmd]: value });
      } catch (e) {
        this._settle(p, e);
        return;
      }
      if (!sent) this._settle(p, new DeviceError('disconnected'));
    });
  }

  _settle(p, err, reply) {
    const i = this.pending.indexOf(p);
    if (i < 0) return;
    this.pending.splice(i, 1);
    clearTimeout(p.timer);
    if (err) p.reject(err);
    else p.resolve(reply);
  }

  _message(text) {
    this.lastMsgAt = Date.now();
    let msg;
    try {
      msg = JSON.parse(text);
    } catch (e) {
      return;
    }
    if (!msg || typeof msg !== 'object' || Array.isArray(msg)) return;
    scrubSecrets(msg);
    if ('code' in msg || 'error' in msg || 'errno' in msg) {
      // A top-level error (no_memory, parse_error, frame_too_large): it answers the oldest request.
      const err = replyError(msg);
      if (err && this.pending.length) this._settle(this.pending[0], err);
      if (err && !this.pending.length) this.emit('deviceError', err);
    }
    for (const key in msg) {
      if (key === 'code' || key === 'error' || key === 'errno') continue;
      const v = msg[key];
      const err = replyError(v);
      let p = null;
      if (v && typeof v === 'object' && typeof v.nonce === 'number') {
        p = this.pending.find((q) => q.cmd === key && q.nonce === v.nonce);
      } else {
        p = this.pending.find((q) => q.cmd === key && q.nonce === null) ||
          (err ? this.pending.find((q) => q.cmd === key) : null);
      }
      if (p) this._settle(p, err, v);
      else this.emit(key, v);
    }
  }
}
