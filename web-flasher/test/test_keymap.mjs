// Node tests for src/keymap.js
//   node test_keymap.mjs
// The golden record is the firmware's default map exactly as encode_map() writes it
// (test/test_keymap.cpp checks the same string), so the page and the firmware agree byte
// for byte on the format.
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
const K = require('../src/keymap.js');

let checks = 0, failed = 0;
const check = (cond, msg) => { checks++; if (!cond) { failed++; console.log('  FAIL', msg); } };
const throws = (fn, re, msg) => {
  try { fn(); check(false, msg + ' (did not throw)'); }
  catch (e) { check(e instanceof K.KeymapError && re.test(e.message), msg + ' -> ' + e.message); }
};
const test = (name, fn) => { console.log(name); fn(); };

const GOLDEN =
  '52434b4d010d00000200e20003000200dc0501005200000000000000010051000000000000000100500000' +
  '000000000001004f00000000000000010028000000000000000200240200000000000001080700000000' +
  '000000010065000000000000000200cd000000000000000200e9000000000000000200ea000000000000' +
  '0001080b00000000000000f8af7b9a';

const reseal = (rec) => { new DataView(rec.buffer).setUint32(rec.length - 4, K.crc32(rec.subarray(0, rec.length - 4)), true); return rec; };

test('crc32', () => {
  check(K.crc32(new TextEncoder().encode('123456789')) === 0xcbf43926, 'CRC-32 check value');
});

test('golden record from the firmware decodes to the config.h defaults', () => {
  const map = K.decode(K.fromHex(GOLDEN));
  check(K.RECORD_SIZE === 142 && GOLDEN.length === 284, 'record size');
  check(map.length === 13, '13 buttons');
  const d = (i) => K.describe(map[i].tap);
  check(d(0) === 'Mute' && K.describe(map[0].hold) === 'Sleep' && map[0].holdMs === 1500, 'Power: tap Mute, hold 1.5 s Sleep');
  check(d(1) === 'Up' && d(2) === 'Down' && d(3) === 'Left' && d(4) === 'Right' && d(5) === 'Enter', 'arrows + OK');
  check(d(6) === 'Back (browser / app)', 'Back');
  check(d(7) === 'Win + D' && d(8) === 'Context menu' && d(9) === 'Play / Pause', 'Home / Menu / TV');
  check(d(10) === 'Volume up' && d(11) === 'Volume down' && d(12) === 'Win + H', 'volume + Mic');
  check(map.slice(1).every((c) => c.hold.kind === 'none' && c.holdMs === 0), 'no other hold actions');
  check(K.toHex(K.encode(map)) === GOLDEN, 'encode(decode(golden)) == golden');
});

test('custom maps round-trip', () => {
  const map = K.decode(K.fromHex(GOLDEN));
  map[6] = { tap: { kind: 'consumer', mods: 0, code: 0x224 }, hold: { kind: 'key', mods: 0, code: 0x29 }, holdMs: 600 };
  map[9] = { tap: { kind: 'key', mods: 0, code: 0x73 }, hold: K.NONE, holdMs: 0 };
  map[12] = { tap: { kind: 'key', mods: 0x40, code: 0x36 }, hold: K.NONE, holdMs: 0 };
  map[8] = { tap: { kind: 'key', mods: 0x03, code: 0 }, hold: K.NONE, holdMs: 0 };
  map[7] = { tap: K.NONE, hold: { kind: 'system', mods: 0, code: 1 }, holdMs: 10000 };
  map[5] = { tap: K.NONE, hold: K.NONE, holdMs: 0 };
  const back = K.decode(K.encode(map));
  check(K.sameMap(back, map), 'decode(encode(map)) == map');
  check(K.describe(map[12].tap) === 'Right Alt + ,' && K.describe(map[8].tap) === 'Ctrl + Shift', 'labels for right-hand and modifier-only keys');
  const j = JSON.parse(JSON.stringify(K.toJSON(map)));
  check(K.sameMap(K.fromJSON(j), map), 'JSON export/import round-trips');
  check(j.buttons[9].tap.label === 'F24', 'JSON carries readable labels');
});

test('bad records are refused', () => {
  const good = K.fromHex(GOLDEN);
  throws(() => K.decode(good.subarray(0, 141)), /length/, 'short record');
  let r = good.slice(); r[0] ^= 1; throws(() => K.decode(reseal(r)), /Not a button map/, 'bad magic');
  r = good.slice(); r[4] = 2; throws(() => K.decode(reseal(r)), /format 2/, 'future format');
  r = good.slice(); r[5] = 14; throws(() => K.decode(reseal(r)), /14 buttons/, 'button count');
  r = good.slice(); r[6] = 1; throws(() => K.decode(reseal(r)), /Reserved/, 'reserved field');
  r = good.slice(); r[20] ^= 0x10; throws(() => K.decode(r), /CRC/, 'CRC mismatch');
  r = good.slice(); r[8 + 12 * 10] = 9; throws(() => K.decode(reseal(r)), /^Mic: unknown action/, 'bad entry names its button');
  r = good.slice(); r[8 + 12 * 10 + 2] = 0xe8; throws(() => K.decode(reseal(r)), /^Mic: key code out of range/, 'key code > 0xE7');
  throws(() => K.fromHex('0g'), /hex/, 'non-hex');
  throws(() => K.fromHex('abc'), /hex/, 'odd length');
});

test('validation rules match rc::validate_button', () => {
  const k = (code, mods = 0) => ({ kind: 'key', mods, code });
  const v = (tap, hold = K.NONE, holdMs = 0) => K.validateButton({ tap, hold, holdMs });
  check(v(k(4)) === null && v(k(0xe7)) === null && v(k(0xe8)) !== null && v(k(0x104)) !== null, 'key range');
  check(v(k(0)) !== null && v(k(0, 0x08)) === null, 'modifier-only keys');
  check(v({ kind: 'consumer', mods: 0, code: 0 }) !== null && v({ kind: 'consumer', mods: 0, code: 0x3ff }) === null && v({ kind: 'consumer', mods: 0, code: 0x400 }) !== null, 'consumer range');
  check(v({ kind: 'consumer', mods: 1, code: 0xe9 }) !== null, 'consumer with modifiers');
  check(v({ kind: 'system', mods: 0, code: 0 }) !== null && v({ kind: 'system', mods: 0, code: 3 }) === null && v({ kind: 'system', mods: 0, code: 4 }) !== null, 'system range');
  check(v({ kind: 'none', mods: 0, code: 1 }) !== null && v({ kind: 'bogus', mods: 0, code: 1 }) !== null, 'empty / unknown kinds');
  check(v(k(4), K.NONE, 500) !== null, 'hold time without hold action');
  check(v(k(4), k(0x29), 99) !== null && v(k(4), k(0x29), 100) === null && v(k(4), k(0x29), 10000) === null && v(k(4), k(0x29), 10001) !== null, 'hold time range');
  check(v(k(4), k(0x29), 600.5) !== null, 'hold time must be an integer');
  throws(() => K.encode([]), /exactly 13/, 'encode needs 13 buttons');
});

test('key tables are consistent', () => {
  const usages = new Set(), codes = new Set();
  for (const key of K.KEYS) {
    check(key.usage >= 4 && key.usage <= 0xe7, 'usage in range: ' + key.label);
    check(!usages.has(key.usage) && !codes.has(key.code), 'no duplicate: ' + key.label);
    usages.add(key.usage); codes.add(key.code);
  }
  check(K.KEYS.length > 100, 'full keyboard table (' + K.KEYS.length + ' keys)');
  for (const c of K.CONSUMER) check(K.validateAction({ kind: 'consumer', mods: 0, code: c.code }) === null, 'consumer usage valid: ' + c.label);
  for (const s of K.SHORTCUTS) check(K.validateAction(s.action) === null, 'shortcut valid: ' + s.label);
  check(K.describe({ kind: 'key', mods: 0x08, code: 0x07 }) === 'Win + D', 'Win + D label');
  check(K.describe({ kind: 'key', mods: 0, code: 0xa0 }) === 'Key 0xA0', 'unknown key label');
  check(K.describe({ kind: 'consumer', mods: 0, code: 0x123 }) === 'Media key 0x123', 'unknown consumer label');
});

test('recording a key from a KeyboardEvent', () => {
  const held = new Set(['ControlLeft', 'AltRight']);
  const a = K.actionFromKeyEvent({ code: 'KeyK', ctrlKey: true, altKey: true }, held);
  check(a && a.code === 0x0e && a.mods === (0x01 | 0x40), 'Ctrl + Right Alt + K');
  const b = K.actionFromKeyEvent({ code: 'F13', shiftKey: true }, new Set());
  check(b && b.code === 0x68 && b.mods === 0x02, 'Shift from event flags when not seen pressed');
  check(K.actionFromKeyEvent({ code: 'Fn' }, new Set()) === null, 'unknown key ignored');
  const m = K.actionFromKeyEvent({ code: 'MediaPlayPause' }, new Set());
  check(m && m.kind === 'consumer' && K.describe(m) === 'Play / Pause', 'keyboard media key becomes a media action');
  check(K.isModifierCode('MetaLeft') && !K.isModifierCode('KeyA'), 'modifier codes');
});

console.log(`\n${checks} checks, ${failed} failed`);
process.exit(failed ? 1 : 0);
