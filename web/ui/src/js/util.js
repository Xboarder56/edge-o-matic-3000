// util.js: helpers every page uses. Text from the device is only ever set as textContent (never
// innerHTML), so nothing it sends can become markup or script.

const $ = (sel, root) => (root || document).querySelector(sel);

// Set as properties, not attributes (their live state).
const H_PROPS = { value: 1, checked: 1, disabled: 1, hidden: 1, selected: 1, indeterminate: 1 };

/*
 * h('div.card.wide', {onclick: fn, title: 'x'}, 'text', child, [more]) builds an element.
 * Strings and numbers become text nodes; null and false are skipped; arrays are flattened.
 */
function h(spec, attrs, ...kids) {
  const parts = spec.split('.');
  const el = document.createElement(parts[0] || 'div');
  if (parts.length > 1) el.className = parts.slice(1).join(' ');
  for (const k in attrs || {}) {
    const v = attrs[k];
    if (k.startsWith('on') && typeof v === 'function') el.addEventListener(k.slice(2), v);
    else if (k === 'text') el.textContent = v == null ? '' : String(v);
    else if (H_PROPS[k]) el[k] = v;
    else if (v != null && v !== false) el.setAttribute(k, v === true ? '' : String(v));
  }
  return add(el, kids);
}

function add(el, ...kids) {
  for (const c of kids) {
    if (c == null || c === false) continue;
    if (Array.isArray(c)) add(el, ...c);
    else el.appendChild(c instanceof Node ? c : document.createTextNode(String(c)));
  }
  return el;
}

function clear(el, ...kids) {
  el.textContent = '';
  return add(el, kids);
}

function setText(el, v) {
  const s = v == null ? '' : String(v);
  if (el.textContent !== s) el.textContent = s;
}

function icon(name) {
  const ns = 'http://www.w3.org/2000/svg';
  const svg = document.createElementNS(ns, 'svg');
  svg.setAttribute('class', 'ic');
  svg.setAttribute('aria-hidden', 'true');
  const use = document.createElementNS(ns, 'use');
  use.setAttribute('href', '#i-' + name);
  svg.appendChild(use);
  return svg;
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const pad2 = (x) => String(x).padStart(2, '0');

function fmtBytes(n) {
  if (n == null) return '-';
  if (n < 1024) return n + ' B';
  if (n < 1048576) return (n / 1024).toFixed(n < 10240 ? 1 : 0) + ' KB';
  return (n / 1048576).toFixed(2) + ' MB';
}

function fmtDur(ms) {
  if (ms == null || ms < 0) return '-';
  const s = Math.floor(ms / 1000);
  const hh = Math.floor(s / 3600);
  const mm = Math.floor(s / 60) % 60;
  return (hh ? hh + ':' + pad2(mm) : mm) + ':' + pad2(s % 60);
}

function fmtMs(ms) {
  if (ms == null) return '-';
  return ms >= 10000 ? (ms / 1000).toFixed(0) + ' s' : ms >= 1000 ? (ms / 1000).toFixed(1) + ' s' : ms + ' ms';
}

const hex8 = (n) => (n >>> 0).toString(16).padStart(8, '0');

// ---- errors: every code the API documents, in plain words (doc/WebSocket.md) ----

const ERR_TEXT = {
  disconnected: 'Not connected to the device.',
  no_answer: 'The device did not answer in time.',
  cancelled: 'Cancelled.',
  unknown_command: 'This firmware does not have that command.',
  parse_error: 'The device could not read the message.',
  busy: 'A firmware update is running. Try again when it is done.',
  updating: 'A firmware update is running. Try again when it is done.',
  invalid_argument: 'The device refused a value.',
  failed: 'The device could not do that.',
  not_found: 'Not found on the device.',
  subcommand_not_found: 'The device does not know that sub-command.',
  subcommand_required: 'The device needs a sub-command.',
  frame_too_large: 'The message was too large for the device.',
  nesting_too_deep: 'The message was nested too deeply for the device.',
  no_memory: 'The device is short of memory. Wait a moment and check the state before trying again.',
  local_only: 'This setting can only be changed on the device itself.',
  session_active: 'A session is running (automatic or plugin mode, or the motor is on). Press STOP or switch to manual with the motor off first.',
  recording_active: 'A recording is being written or saved. Stop it, or wait until it has been saved.',
  no_sd: 'There is no SD card. The card is only read at power-on: put it in and restart.',
  open_failed: 'The recording file could not be opened on the card.',
  save_failed: 'The file could not be saved completely on the card.',
  saving: 'The last recording is still being saved. Try again in a moment.',
  timeout: 'The device did not get to it in time. Check the state before trying again.',
  too_large: 'The file is too large for the device.',
  no_upload: 'The upload is no longer open on the device (another app may have started one).',
  bad_offset: 'The device expected another part of the file.',
  invalid_json: 'The file is not a valid plugin (JSON object).',
  crc_mismatch: 'The file was damaged on the way (checksum mismatch).',
  name_mismatch: 'The name inside the file is not the plugin name.',
  write_failed: 'The SD card could not be written.',
  read_failed: 'The SD card could not be read.',
  path_too_long: 'The plugin file path is too long for the device: rename it on the card.',
};

const ERRNO_CODE = { 1: 'invalid_argument', '-1': 'failed', 255: 'not_found', 253: 'subcommand_not_found', 254: 'subcommand_required' };

// Device "error" texts that only repeat what the code says.
const ERR_PLAIN = /^(NOT IMPLEMENTED|Out of memory|Frame too large|JSON nested too deeply)$/i;

class DeviceError extends Error {
  constructor(code, detail, reply) {
    let text = ERR_TEXT[code] || 'The device refused (' + code + ').';
    if (detail && !ERR_PLAIN.test(detail)) text += ' (' + detail + ')';
    super(text);
    this.code = code;
    this.reply = reply || null;
  }
}

// The error a reply carries, or null.
function replyError(v) {
  if (!v || typeof v !== 'object' || Array.isArray(v)) return null;
  const errno = typeof v.errno === 'number' && v.errno !== 0 ? v.errno : null;
  if (!v.code && !v.error && errno == null) return null;
  return new DeviceError(v.code || ERRNO_CODE[errno] || 'failed', typeof v.error === 'string' ? v.error : '', v);
}

// ---- CRC-32 (zlib's) and base64 ----

const CRC_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[n] = c >>> 0;
  }
  return t;
})();

// crc32(bytes) or, to go on, crc32(more, crcSoFar).
function crc32(bytes, crc) {
  let c = (crc || 0) ^ 0xffffffff;
  for (let i = 0; i < bytes.length; i++) c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

function b64decode(s) {
  const bin = atob(s);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function b64encode(bytes) {
  let s = '';
  for (let i = 0; i < bytes.length; i += 0x8000) s += String.fromCharCode.apply(null, bytes.subarray(i, i + 0x8000));
  return btoa(s);
}

function saveFile(name, parts, type) {
  const url = URL.createObjectURL(new Blob(parts, { type: type || 'application/octet-stream' }));
  const a = h('a', { href: url, download: name, hidden: true });
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 60000);
}

function store_get(key, def) {
  try {
    const v = localStorage.getItem('eom.' + key);
    return v == null ? def : JSON.parse(v);
  } catch (e) {
    return def;
  }
}

function store_put(key, v) {
  try {
    localStorage.setItem('eom.' + key, JSON.stringify(v));
  } catch (e) {
    // private mode: not kept
  }
}
