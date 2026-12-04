// settings_meta.js: names and groups for the settings configSchema describes, and one control per
// setting. Ranges, types, help, "restart" and "localOnly" come from the device (configSchema);
// only the names people know from the device's menus and the grouping are kept here.

const LABELS = {
  sensitivity_threshold: 'Arousal Limit',
  motor_max_speed: 'Motor Max Speed',
  motor_min_speed: 'Motor Min Speed',
  motor_ramp_time_s: 'Motor Ramp Time',
  cooldown_delay_ms: 'Cooldown Delay',
  cooldown_random_ms: 'Cooldown Jitter',
  arousal_holdoff_ms: 'Arousal Hold-Off',
  arousal_early_stop: 'Early Stop',
  arousal_limit_floor_percent: 'Limit Floor',
  calibrate_limit_percent: 'Calibrate Limit Percent',
  vibration_mode: 'Vibration Mode',
  sensor_sensitivity: 'Sensor Sensitivity',
  pressure_smoothing: 'Pressure Smoothing',
  use_average_values: 'Use Average Values',
  update_frequency_hz: 'Update Frequency',
  arousal_decay_rate: 'Arousal Decay Rate',
  arousal_decay_mode: 'Arousal Decay Mode',
  arousal_peak_min_amplitude: 'Arousal Peak Min',
  arousal_drift_follow_s: 'Drift Follow',
  od_detection_armed: 'Detection Armed',
  od_mode: 'Detection Mode',
  od_arousal_gate_percent: 'Arousal Gate',
  od_sustained_threshold: 'Sustained Threshold',
  od_peak_min_amplitude: 'Peak Min Amplitude',
  od_rhythmic_min_peaks: 'Rhythmic Min Peaks',
  od_rhythmic_interval_min_ms: 'Rhythm Interval Min',
  od_rhythmic_interval_max_ms: 'Rhythm Interval Max',
  od_rhythmic_interval_variance_ms: 'Rhythm Variance',
  od_rhythmic_timeout_ms: 'Rhythm Timeout',
  od_relax_gate: 'Relax Gate',
  od_relax_gate_counts: 'Relax Gate Level',
  od_sustained_fallback_ms: 'Sustained Fallback',
  od_sustained_dropout_ms: 'Sustained Dropout',
  od_recovery_ms: 'Recovery Time',
  od_auto_rezero_ms: 'Auto Re-zero',
  od_auto_rezero_before_orgasm: 'Re-zero Before Orgasm',
  od_clench_arousal_boost: 'Clench Arousal Boost',
  od_clench_arousal_boost_amount: 'Boost Amount',
  record_auto_sessions: 'Auto CSV Record',
  record_knob_marks: 'Knob Marks',
  led_brightness: 'LED Brightness',
  screen_dim_seconds: 'Screen Dim Delay',
  screen_timeout_seconds: 'Screen Timeout',
  enable_screensaver: 'Screensaver',
  reverse_menu_scroll: 'Reverse Menu Scroll',
  denial_count_mode: 'Denial Count Display',
  language_file_name: 'Language File',
  wifi_on: 'Enable WiFi',
  wifi_ssid: 'WiFi Network',
  wifi_key: 'WiFi Password',
  hostname: 'Host Name',
  mdns_enabled: 'mDNS',
  websocket_port: 'WebSocket Port',
  bt_on: 'Enable Bluetooth',
  bt_display_name: 'Bluetooth Name',
  force_bt_coex: 'Bluetooth With WiFi',
  use_ssl: 'Use SSL',
  ssl_cacert_path: 'SSL Certificate File',
  ssl_prvtkey_path: 'SSL Key File',
  time_zone: 'Time Zone',
  remote_console_enabled: 'Remote Console',
  store_command_history: 'Store Command History',
  console_basic_mode: 'Console Basic Mode',
  classic_serial: 'Classic Serial Output',
  remote_update_url: 'Update Channel URL',
};

const ENUM_LABELS = {
  od_mode: ['Auto', 'Rhythmic Only', 'Sustained Only'],
  vibration_mode: ['Global Sync', 'Ramp / Stop', 'Depletion', 'Enhancement', 'Pattern'],
  denial_count_mode: ['Decimal', '8-Bit', 'Hex'],
};

// The orgasm-detection groups follow doc/UserGuide.md, "How orgasm detection works".
const GROUPS = [
  {
    title: 'Edging',
    keys: ['sensitivity_threshold', 'motor_max_speed', 'motor_min_speed', 'motor_ramp_time_s', 'cooldown_delay_ms',
      'cooldown_random_ms', 'arousal_holdoff_ms', 'arousal_early_stop', 'arousal_limit_floor_percent',
      'calibrate_limit_percent', 'vibration_mode'],
  },
  {
    title: 'Arousal and sensor',
    keys: ['sensor_sensitivity', 'pressure_smoothing', 'use_average_values', 'update_frequency_hz',
      'arousal_decay_mode', 'arousal_peak_min_amplitude', 'arousal_drift_follow_s'],
  },
  {
    title: 'Orgasm detection: start here',
    intro: 'The detector waits for a clench (pressure Sustained Threshold above rest, once arousal reaches the Arousal Gate), then reports an orgasm by the rhythm rule or the long-clench rule. It does not decide when the motor stops: that is arousal against the Arousal Limit.',
    keys: ['od_detection_armed', 'od_mode', 'od_arousal_gate_percent', 'od_sustained_threshold'],
  },
  {
    title: 'Orgasm detection: rhythm rule',
    intro: 'A series of evenly spaced contractions: Rhythmic Min Peaks of them, Rhythm Interval Min to Max apart, no more uneven than Rhythm Variance.',
    keys: ['od_peak_min_amplitude', 'od_rhythmic_min_peaks', 'od_rhythmic_interval_min_ms', 'od_rhythmic_interval_max_ms',
      'od_rhythmic_interval_variance_ms', 'od_rhythmic_timeout_ms', 'od_relax_gate', 'od_relax_gate_counts'],
  },
  {
    title: 'Orgasm detection: long-clench rule',
    intro: 'A clench that lasts Sustained Fallback without letting go for longer than Sustained Dropout.',
    keys: ['od_sustained_fallback_ms', 'od_sustained_dropout_ms'],
  },
  {
    title: 'Orgasm detection: advanced',
    intro: 'Arousal Decay Rate is not a detector setting; it is here as in the user guide. It changes edging.',
    keys: ['od_recovery_ms', 'od_auto_rezero_ms', 'od_auto_rezero_before_orgasm', 'od_clench_arousal_boost',
      'od_clench_arousal_boost_amount', 'arousal_decay_rate'],
  },
  { title: 'Recording', keys: ['record_auto_sessions', 'record_knob_marks'] },
  {
    title: 'Display and buttons',
    keys: ['led_brightness', 'screen_dim_seconds', 'screen_timeout_seconds', 'enable_screensaver', 'reverse_menu_scroll',
      'denial_count_mode', 'language_file_name'],
  },
  {
    title: 'Network',
    intro: 'Most of these take effect only after a restart. A changed network or host name can move the device to another address: this page may not find it again.',
    keys: ['wifi_on', 'wifi_ssid', 'wifi_key', 'hostname', 'mdns_enabled', 'websocket_port', 'time_zone', 'bt_on',
      'bt_display_name', 'force_bt_coex', 'use_ssl', 'ssl_cacert_path', 'ssl_prvtkey_path', 'remote_console_enabled'],
  },
  { title: 'Console and system', keys: ['store_command_history', 'console_basic_mode', 'classic_serial', 'remote_update_url'] },
];

const LOCAL_HINT = {
  remote_console_enabled: 'Change it on the device: Networking > Remote Console.',
};

// Settings on the Control page, applied as soon as they change. Steps for the - and + buttons.
const QUICK = {
  sensitivity_threshold: 10,
  motor_max_speed: 5,
  motor_min_speed: 5,
  motor_ramp_time_s: 5,
  arousal_early_stop: 0,
  od_clench_arousal_boost: 0,
  od_clench_arousal_boost_amount: 1,
  od_detection_armed: 0,
  vibration_mode: 0,
};

function labelOf(key) {
  return LABELS[key] || key.replace(/_/g, ' ').replace(/\b\w/g, (c) => c.toUpperCase());
}

function enumLabel(key, i, raw) {
  const l = ENUM_LABELS[key];
  return l && l[i] ? l[i] : String(raw).replace(/_/g, ' ');
}

function rangeHint(it) {
  if (it.type !== 'int') return '';
  if (it.minNonZero) return '0 (off) or ' + it.minNonZero + (it.max != null ? ' to ' + it.max : ' or more');
  if (it.min != null && it.max != null) return it.min + ' to ' + it.max;
  if (it.min != null) return it.min + ' or more';
  return '';
}

function valueText(it, v) {
  if (it.type === 'bool') return v ? 'On' : 'Off';
  if (it.type === 'enum') return enumLabel(it.key, v, (it.values || [])[v]);
  return v == null ? '' : String(v);
}

/*
 * The control for one setting. Returns a field: {key, item, el, input, set(v), get(), dirty()}.
 * The Wi-Fi password (secret) is write-only: its box starts empty and is never filled.
 * A setting the device takes only from its own menu (localOnly) is shown as text.
 * opts.event: the input event that calls onChange ('input' by default, 'change' to apply at once).
 * opts.step: adds - and + buttons to a number.
 */
function makeField(it, onChange, opts) {
  opts = opts || {};
  const key = it.key;
  const name = labelOf(key);
  let input = null;
  let ro = null;
  if (it.localOnly) {
    ro = h('span.ro');
  } else if (it.type === 'bool') {
    input = h('input', { type: 'checkbox', role: 'switch', 'aria-label': name });
  } else if (it.type === 'enum') {
    input = h('select', { 'aria-label': name }, (it.values || []).map((v, i) => h('option', { value: String(i), text: enumLabel(key, i, v) })));
  } else if (it.type === 'int') {
    input = h('input', { type: 'number', inputmode: 'numeric', step: 1, min: it.min, max: it.max, 'aria-label': name });
  } else if (it.secret) {
    input = h('input', { type: 'password', autocomplete: 'new-password', maxlength: it.maxLen, placeholder: 'Hidden: type to replace', 'aria-label': name });
  } else {
    input = h('input', { type: 'text', autocomplete: 'off', spellcheck: 'false', maxlength: it.maxLen, 'aria-label': name });
  }

  const f = { key, item: it, input, base: undefined };
  f.get = () => {
    if (it.type === 'bool') return input.checked;
    if (it.type === 'enum') return Number(input.value);
    if (it.type === 'int') return input.value.trim() === '' ? NaN : Number(input.value);
    return input.value;
  };
  f.set = (v) => {
    f.base = v;
    if (ro) setText(ro, valueText(it, v));
    else if (it.secret) input.value = '';
    else if (it.type === 'bool') input.checked = !!v;
    else input.value = v == null ? '' : String(v);
  };
  f.dirty = () => {
    if (!input) return false;
    if (it.secret) return input.value !== '';
    const b = f.base == null && it.type === 'string' ? '' : f.base;
    return f.get() !== b;
  };
  f.valid = () => it.type !== 'int' || Number.isInteger(f.get());

  let ctl = input || ro;
  if (input) input.addEventListener(opts.event || (it.type === 'bool' || it.type === 'enum' ? 'change' : 'input'), () => onChange(f));
  if (input && it.type === 'int' && opts.step) {
    const bump = (d) => {
      const v = Number.isFinite(f.get()) ? f.get() : f.base || 0;
      let n = v + d;
      if (it.min != null) n = Math.max(it.min, n);
      if (it.max != null) n = Math.min(it.max, n);
      input.value = String(n);
      onChange(f);
    };
    ctl = [h('button.small', { type: 'button', text: '-', 'aria-label': name + ' down', onclick: () => bump(-opts.step) }), input,
      h('button.small', { type: 'button', text: '+', 'aria-label': name + ' up', onclick: () => bump(opts.step) })];
  }

  const hint = rangeHint(it);
  let help = null;
  if (it.localOnly) help = h('p.help', { text: LOCAL_HINT[key] || 'Change it on the device.' });
  else if (it.help && it.help.length <= 110) help = h('p.help', { text: it.help });
  else if (it.help) {
    // The first sentence shows; the rest opens below it.
    const cut = it.help.indexOf('. ');
    const split = cut > 0 && cut < 100;
    help = h('details.help', null, h('summary', { text: split ? it.help.slice(0, cut + 1) : it.help.slice(0, 90) + '...' }),
      h('p', { text: split ? it.help.slice(cut + 2) : it.help }));
  }
  f.el = h('div.field', { 'data-key': key },
    h('div', null,
      h('div.name', null, name,
        it.restart ? h('span.badge', { text: 'restart', title: 'Takes effect after a restart' }) : null,
        it.localOnly ? h('span.badge.local', { text: 'device only' }) : null),
      (f.keyEl = h('div.key', { text: key + (hint ? ' - ' + hint : '') }))),
    h('div.ctl', null, ctl, it.unit ? h('span.unit', { text: it.unit }) : null),
    help);
  return f;
}
