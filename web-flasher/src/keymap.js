/*
 * keymap.js -- RC003 Bridge button-map record and key tables, in plain JavaScript.
 *
 * The record is the one the firmware stores in /rc003/keymap.bin and exchanges over the
 * serial console (`map get` / `map try <hex>`); see firmware/RC003Bridge/keymap.h. The
 * validation rules here mirror rc::validate_button(), so the page refuses what the board
 * would refuse, before anything is sent. The board checks again anyway.
 *
 * No browser APIs. The same file runs in the flasher page and in the Node tests
 * (module.exports at the bottom).
 */
(function (root) {
  'use strict';

  const MAGIC = 0x4d4b4352;            // "RCKM"
  const FORMAT = 1;
  const ENTRY_SIZE = 10;
  const BUTTONS = ['Power', 'Up', 'Down', 'Left', 'Right', 'OK', 'Back', 'Home', 'Menu', 'TV', 'Vol+', 'Vol-', 'Mic'];
  const RECORD_SIZE = 8 + BUTTONS.length * ENTRY_SIZE + 4;   // 142
  const MIN_HOLD_MS = 100, MAX_HOLD_MS = 10000, DEFAULT_HOLD_MS = 600;

  const KIND = { none: 0, key: 1, consumer: 2, system: 3 };
  const KIND_NAME = ['none', 'key', 'consumer', 'system'];
  const NONE = Object.freeze({ kind: 'none', mods: 0, code: 0 });

  class KeymapError extends Error {
    constructor(message, button) { super(message); this.name = 'KeymapError'; this.button = button; }
  }

  // ---- CRC-32 (IEEE, as zlib) -----------------------------------------------------------
  const CRC_TABLE = (() => {
    const t = new Uint32Array(256);
    for (let n = 0; n < 256; n++) {
      let c = n;
      for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
      t[n] = c >>> 0;
    }
    return t;
  })();
  function crc32(data) {
    let c = 0xffffffff;
    for (let i = 0; i < data.length; i++) c = CRC_TABLE[(c ^ data[i]) & 0xff] ^ (c >>> 8);
    return (c ^ 0xffffffff) >>> 0;
  }

  // ---- validation (same rules as rc::validate_button) ---------------------------------------
  function validateAction(a) {
    if (!a || !(a.kind in KIND)) return 'unknown action type';
    const { mods, code } = a;
    if (!Number.isInteger(mods) || mods < 0 || mods > 0xff || !Number.isInteger(code) || code < 0 || code > 0xffff) return 'bad numbers';
    switch (a.kind) {
      case 'none': return mods === 0 && code === 0 ? null : 'empty action carries data';
      case 'key':
        if (code > 0xe7) return 'key code out of range';
        if (code === 0 && mods === 0) return 'key with no code and no modifier';
        return null;
      case 'consumer': return mods === 0 && code >= 1 && code <= 0x3ff ? null : 'media key out of range';
      case 'system': return mods === 0 && code >= 1 && code <= 3 ? null : 'system action out of range';
    }
    return 'unknown action type';
  }

  function validateButton(c) {
    if (!c) return 'missing';
    const why = validateAction(c.tap) || validateAction(c.hold);
    if (why) return why;
    if (!Number.isInteger(c.holdMs)) return 'bad hold time';
    if (c.hold.kind === 'none') return c.holdMs === 0 ? null : 'hold time without hold action';
    if (c.holdMs < MIN_HOLD_MS || c.holdMs > MAX_HOLD_MS) return 'hold time out of range';
    return null;
  }

  function validateMap(map) {
    if (!Array.isArray(map) || map.length !== BUTTONS.length) throw new KeymapError('A map needs exactly ' + BUTTONS.length + ' buttons.');
    map.forEach((c, i) => {
      const why = validateButton(c);
      if (why) throw new KeymapError(BUTTONS[i] + ': ' + why, i);
    });
  }

  // ---- record ---------------------------------------------------------------------------------
  function encode(map) {
    validateMap(map);
    const out = new Uint8Array(RECORD_SIZE), dv = new DataView(out.buffer);
    dv.setUint32(0, MAGIC, true);
    out[4] = FORMAT;
    out[5] = BUTTONS.length;
    map.forEach((c, i) => {
      const o = 8 + i * ENTRY_SIZE;
      [c.tap, c.hold].forEach((a, k) => {
        out[o + 4 * k] = KIND[a.kind];
        out[o + 4 * k + 1] = a.mods;
        dv.setUint16(o + 4 * k + 2, a.code, true);
      });
      dv.setUint16(o + 8, c.holdMs, true);
    });
    dv.setUint32(RECORD_SIZE - 4, crc32(out.subarray(0, RECORD_SIZE - 4)), true);
    return out;
  }

  function decode(rec) {
    if (!(rec instanceof Uint8Array) || rec.length !== RECORD_SIZE) throw new KeymapError('Wrong length for a button map.');
    const dv = new DataView(rec.buffer, rec.byteOffset, rec.length);
    if (dv.getUint32(0, true) !== MAGIC) throw new KeymapError('Not a button map.');
    if (rec[4] !== FORMAT) throw new KeymapError('Button map format ' + rec[4] + ' is not supported by this page (it knows format ' + FORMAT + ').');
    if (rec[5] !== BUTTONS.length) throw new KeymapError('Button map has ' + rec[5] + ' buttons; this page knows ' + BUTTONS.length + '.');
    if (dv.getUint16(6, true) !== 0) throw new KeymapError('Reserved field is not zero.');
    if (dv.getUint32(RECORD_SIZE - 4, true) !== crc32(rec.subarray(0, RECORD_SIZE - 4))) throw new KeymapError('Button map CRC mismatch.');
    const map = BUTTONS.map((_, i) => {
      const o = 8 + i * ENTRY_SIZE;
      const act = (k) => {
        const kind = KIND_NAME[rec[o + 4 * k]];
        if (!kind) throw new KeymapError(BUTTONS[i] + ': unknown action type', i);
        return { kind, mods: rec[o + 4 * k + 1], code: dv.getUint16(o + 4 * k + 2, true) };
      };
      return { tap: act(0), hold: act(1), holdMs: dv.getUint16(o + 8, true) };
    });
    validateMap(map);
    return map;
  }

  function toHex(bytes) { return Array.from(bytes, (b) => b.toString(16).padStart(2, '0')).join(''); }
  function fromHex(s) {
    if (typeof s !== 'string' || s.length % 2 || /[^0-9a-f]/i.test(s)) throw new KeymapError('Not a hex string.');
    const out = new Uint8Array(s.length / 2);
    for (let i = 0; i < out.length; i++) out[i] = parseInt(s.substr(2 * i, 2), 16);
    return out;
  }

  // ---- names ------------------------------------------------------------------------------------
  const MODS = [
    { bit: 0x01, name: 'Ctrl', side: 'Left', code: 'ControlLeft' }, { bit: 0x02, name: 'Shift', side: 'Left', code: 'ShiftLeft' },
    { bit: 0x04, name: 'Alt', side: 'Left', code: 'AltLeft' }, { bit: 0x08, name: 'Win', side: 'Left', code: 'MetaLeft' },
    { bit: 0x10, name: 'Ctrl', side: 'Right', code: 'ControlRight' }, { bit: 0x20, name: 'Shift', side: 'Right', code: 'ShiftRight' },
    { bit: 0x40, name: 'Alt', side: 'Right', code: 'AltRight' }, { bit: 0x80, name: 'Win', side: 'Right', code: 'MetaRight' },
  ];

  // Keyboard page usages: [usage, label, KeyboardEvent.code, group]
  const KEYS = [];
  const addKey = (usage, label, code, group) => KEYS.push({ usage, label, code, group });
  for (let i = 0; i < 26; i++) addKey(0x04 + i, String.fromCharCode(65 + i), 'Key' + String.fromCharCode(65 + i), 'Letters');
  for (let i = 1; i <= 10; i++) addKey(0x1d + i, String(i % 10), 'Digit' + (i % 10), 'Digits');
  [[0x28, 'Enter', 'Enter'], [0x29, 'Esc', 'Escape'], [0x2a, 'Backspace', 'Backspace'], [0x2b, 'Tab', 'Tab'], [0x2c, 'Space', 'Space'],
   [0x39, 'Caps Lock', 'CapsLock'], [0x46, 'Print Screen', 'PrintScreen'], [0x47, 'Scroll Lock', 'ScrollLock'], [0x48, 'Pause', 'Pause'],
   [0x65, 'Context menu', 'ContextMenu']].forEach(([u, l, c]) => addKey(u, l, c, 'Editing & system'));
  [[0x52, 'Up', 'ArrowUp'], [0x51, 'Down', 'ArrowDown'], [0x50, 'Left', 'ArrowLeft'], [0x4f, 'Right', 'ArrowRight'],
   [0x4a, 'Home', 'Home'], [0x4d, 'End', 'End'], [0x4b, 'Page Up', 'PageUp'], [0x4e, 'Page Down', 'PageDown'],
   [0x49, 'Insert', 'Insert'], [0x4c, 'Delete', 'Delete']].forEach(([u, l, c]) => addKey(u, l, c, 'Navigation'));
  for (let i = 1; i <= 12; i++) addKey(0x39 + i, 'F' + i, 'F' + i, 'Function keys');
  for (let i = 13; i <= 24; i++) addKey(0x5b + i, 'F' + i, 'F' + i, 'Function keys');
  [[0x2d, '-', 'Minus'], [0x2e, '=', 'Equal'], [0x2f, '[', 'BracketLeft'], [0x30, ']', 'BracketRight'], [0x31, '\\', 'Backslash'],
   [0x33, ';', 'Semicolon'], [0x34, "'", 'Quote'], [0x35, '`', 'Backquote'], [0x36, ',', 'Comma'], [0x37, '.', 'Period'],
   [0x38, '/', 'Slash'], [0x64, '\\ (ISO)', 'IntlBackslash'], [0x87, 'Ro', 'IntlRo'], [0x89, 'Yen', 'IntlYen'],
   [0x90, 'Lang1 (Hangul/Kana)', 'Lang1'], [0x91, 'Lang2 (Hanja/Eisu)', 'Lang2']].forEach(([u, l, c]) => addKey(u, l, c, 'Punctuation & language'));
  [[0x53, 'Num Lock', 'NumLock'], [0x54, 'Num /', 'NumpadDivide'], [0x55, 'Num *', 'NumpadMultiply'], [0x56, 'Num -', 'NumpadSubtract'],
   [0x57, 'Num +', 'NumpadAdd'], [0x58, 'Num Enter', 'NumpadEnter'], [0x63, 'Num .', 'NumpadDecimal'], [0x67, 'Num =', 'NumpadEqual']]
    .forEach(([u, l, c]) => addKey(u, l, c, 'Numpad'));
  for (let i = 1; i <= 10; i++) addKey(0x58 + i, 'Num ' + (i % 10), 'Numpad' + (i % 10), 'Numpad');
  const KEY_BY_USAGE = new Map(KEYS.map((k) => [k.usage, k]));
  const KEY_BY_CODE = new Map(KEYS.map((k) => [k.code, k]));

  const CONSUMER = [
    [0x0cd, 'Play / Pause'], [0x0b5, 'Next track'], [0x0b6, 'Previous track'], [0x0b7, 'Stop'], [0x0b3, 'Fast forward'], [0x0b4, 'Rewind'],
    [0x0e2, 'Mute'], [0x0e9, 'Volume up'], [0x0ea, 'Volume down'], [0x06f, 'Brightness up'], [0x070, 'Brightness down'],
    [0x224, 'Back (browser / app)'], [0x225, 'Forward (browser / app)'], [0x223, 'Browser home'], [0x227, 'Refresh'], [0x226, 'Stop loading'],
    [0x221, 'Search'], [0x22a, 'Favourites'], [0x183, 'Media player'], [0x18a, 'Mail'], [0x192, 'Calculator'], [0x194, 'File Explorer'],
  ].map(([code, label]) => ({ code, label }));
  const CONSUMER_BY_CODE = new Map(CONSUMER.map((c) => [c.code, c]));

  const SYSTEM = [{ code: 2, label: 'Sleep' }, { code: 1, label: 'Power off' }, { code: 3, label: 'Wake' }];

  const key = (code, mods = 0) => ({ kind: 'key', mods, code });
  const SHORTCUTS = [
    ['Show desktop (Win + D)', key(0x07, 0x08)], ['Voice typing (Win + H)', key(0x0b, 0x08)], ['Task view (Win + Tab)', key(0x2b, 0x08)],
    ['Switch app (Alt + Tab)', key(0x2b, 0x04)], ['Close window (Alt + F4)', key(0x3d, 0x04)], ['Close tab (Ctrl + W)', key(0x1a, 0x01)],
    ['Next tab (Ctrl + Tab)', key(0x2b, 0x01)], ['Full screen (F11)', key(0x44)], ['Lock PC (Win + L)', key(0x0f, 0x08)],
    ['Screenshot (Win + Shift + S)', key(0x16, 0x0a)], ['Quick settings (Win + A)', key(0x04, 0x08)], ['Notifications (Win + N)', key(0x11, 0x08)],
    ['Desktop left (Ctrl + Win + Left)', key(0x50, 0x09)], ['Desktop right (Ctrl + Win + Right)', key(0x4f, 0x09)],
  ].map(([label, action]) => ({ label, action }));

  const hex4 = (n) => '0x' + n.toString(16).toUpperCase().padStart(n > 0xff ? 3 : 2, '0');

  function modNames(mods) {
    const out = [];
    for (const name of ['Ctrl', 'Shift', 'Alt', 'Win']) {
      const l = MODS.find((m) => m.name === name && m.side === 'Left'), r = MODS.find((m) => m.name === name && m.side === 'Right');
      if (mods & l.bit) out.push(name);
      if (mods & r.bit) out.push('Right ' + name);
    }
    return out;
  }

  function describe(a) {
    if (!a || a.kind === 'none') return 'Nothing';
    if (a.kind === 'key') {
      const parts = modNames(a.mods);
      if (a.code) { const k = KEY_BY_USAGE.get(a.code); parts.push(k ? k.label : 'Key ' + hex4(a.code)); }
      return parts.join(' + ');
    }
    if (a.kind === 'consumer') { const c = CONSUMER_BY_CODE.get(a.code); return c ? c.label : 'Media key ' + hex4(a.code); }
    const s = SYSTEM.find((x) => x.code === a.code);
    return s ? s.label : 'System ' + a.code;
  }

  // Media keys on a PC keyboard (KeyboardEvent.code) -> consumer usage
  const MEDIA_CODES = new Map([
    ['MediaPlayPause', 0x0cd], ['MediaTrackNext', 0x0b5], ['MediaTrackPrevious', 0x0b6], ['MediaStop', 0x0b7],
    ['AudioVolumeMute', 0x0e2], ['AudioVolumeUp', 0x0e9], ['AudioVolumeDown', 0x0ea], ['BrowserBack', 0x224],
    ['BrowserForward', 0x225], ['BrowserHome', 0x223], ['BrowserRefresh', 0x227], ['BrowserSearch', 0x221],
    ['BrowserFavorites', 0x22a], ['LaunchMail', 0x18a], ['LaunchApp2', 0x192], ['LaunchApp1', 0x194], ['MediaSelect', 0x183],
  ]);

  // KeyboardEvent -> action (a key with modifiers, or a media key), or null if it cannot be
  // sent. `held` is the Set of modifier KeyboardEvent.codes currently down.
  function actionFromKeyEvent(ev, held) {
    if (MEDIA_CODES.has(ev.code)) return { kind: 'consumer', mods: 0, code: MEDIA_CODES.get(ev.code) };
    let mods = held ? modsFromHeld(held) : 0;
    // A modifier pressed before the page had focus is only visible in the event's flags.
    if (ev.ctrlKey && !(mods & 0x11)) mods |= 0x01;
    if (ev.shiftKey && !(mods & 0x22)) mods |= 0x02;
    if (ev.altKey && !(mods & 0x44)) mods |= 0x04;
    if (ev.metaKey && !(mods & 0x88)) mods |= 0x08;
    const k = KEY_BY_CODE.get(ev.code);
    return k ? key(k.usage, mods) : null;
  }
  const isModifierCode = (code) => MODS.some((m) => m.code === code);
  function modsFromHeld(held) { let mods = 0; for (const m of MODS) if (held.has(m.code)) mods |= m.bit; return mods; }

  // ---- JSON for export / import -------------------------------------------------------------
  function toJSON(map) {
    validateMap(map);
    const act = (a) => ({ kind: a.kind, mods: a.mods, code: a.code, label: describe(a) });
    return {
      format: 'rc003-bridge-keymap', version: FORMAT,
      buttons: BUTTONS.map((name, i) => ({ button: name, tap: act(map[i].tap), hold: act(map[i].hold), holdMs: map[i].holdMs })),
    };
  }
  function fromJSON(obj) {
    if (!obj || obj.format !== 'rc003-bridge-keymap') throw new KeymapError('Not an RC003 Bridge button map file.');
    if (obj.version !== FORMAT) throw new KeymapError('Button map file version ' + obj.version + ' is not supported.');
    if (!Array.isArray(obj.buttons)) throw new KeymapError('The file has no buttons.');
    const byName = new Map(obj.buttons.map((b) => [b && b.button, b]));
    const act = (a) => ({ kind: a && a.kind, mods: a && a.mods, code: a && a.code });
    const map = BUTTONS.map((name) => {
      const b = byName.get(name);
      if (!b) throw new KeymapError('The file has no entry for ' + name + '.');
      return { tap: act(b.tap), hold: act(b.hold), holdMs: b.holdMs };
    });
    validateMap(map);
    return map;
  }

  const clone = (map) => map.map((c) => ({ tap: { ...c.tap }, hold: { ...c.hold }, holdMs: c.holdMs }));
  const sameAction = (a, b) => a.kind === b.kind && a.mods === b.mods && a.code === b.code;
  const sameMap = (a, b) => a.length === b.length && a.every((c, i) => sameAction(c.tap, b[i].tap) && sameAction(c.hold, b[i].hold) && c.holdMs === b[i].holdMs);

  const api = {
    MAGIC, FORMAT, RECORD_SIZE, BUTTONS, MIN_HOLD_MS, MAX_HOLD_MS, DEFAULT_HOLD_MS, NONE, MODS, KEYS, CONSUMER, SYSTEM, SHORTCUTS,
    KeymapError, crc32, validateAction, validateButton, validateMap, encode, decode, toHex, fromHex, describe, modNames,
    actionFromKeyEvent, isModifierCode, modsFromHeld, toJSON, fromJSON, clone, sameAction, sameMap,
  };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.RcKeymap = api;
})(typeof globalThis !== 'undefined' ? globalThis : this);
