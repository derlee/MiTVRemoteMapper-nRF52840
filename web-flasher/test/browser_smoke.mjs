// End-to-end smoke test of index.html in real Chrome with a simulated board.
//   node browser_smoke.mjs <url> <screenshot-dir> <fixtures-dir>
//   (CHROME_PATH=/path/to/chrome to use another browser; empty: playwright's own)
// The fake navigator.serial models: app port (239A:8029) -> 1200-baud touch -> bootloader
// port (239A:0029) running the same mock bootloader rules as test_dfu.mjs -> app port back.
// The app port also answers the console's button-map commands like firmware 0.2.0
// (console.cpp / keymap_store.cpp), or like 0.1.0 in the 'oldfw' scenario.
import { createRequire } from 'node:module';
import { execSync } from 'node:child_process';
import { readFileSync } from 'node:fs';

// Use a local playwright if installed, else the global one (npm i -g playwright).
const require = createRequire(import.meta.url);
let pw;
try { pw = require('playwright'); } catch { pw = require(execSync('npm root -g').toString().trim() + '/playwright'); }
const { chromium } = pw;

const [url, shots, fx] = process.argv.slice(2);
let checks = 0, failed = 0;
const check = (c, m) => { checks++; if (!c) { failed++; console.log('  FAIL', m); } else console.log('  ok', m); };

function fakeSerial(scenario) {
  const M = (window.__mock = { scenario, boot: null, events: [], cmds: [] });
  // Button map store, same rules as keymap_store.cpp. Default = config.h (golden record).
  const DEFAULT_HEX = '52434b4d010d00000200e20003000200dc0501005200000000000000010051000000000000000100500000' +
    '000000000001004f00000000000000010028000000000000000200240200000000000001080700000000' +
    '000000010065000000000000000200cd000000000000000200e9000000000000000200ea000000000000' +
    '0001080b00000000000000f8af7b9a';
  M.live = DEFAULT_HEX; M.saved = null;
  const source = () => (M.saved ? (M.live === M.saved ? 'saved' : 'unsaved') : M.live === DEFAULT_HEX ? 'defaults' : 'unsaved');
  function consoleCommand(cmd) {
    const K = window.RcKeymap;
    M.cmds.push(cmd);
    if (cmd === 'status') return 'RC003 Bridge ' + (M.scenario === 'oldfw' ? '0.1.0' : '0.2.0') + '\r\nBLE state     : scanning\r\n';
    if (M.scenario === 'oldfw') return 'Unknown command: ' + cmd + '\r\nCommands: help, status, pair, forget, raw on|off, keys, dfu, reboot\r\n';
    if (cmd === 'version') return '@ver 0.2.0 map1\r\n';
    if (cmd === 'map get') return '@map ' + M.live + ' ' + source() + '\r\n';
    if (cmd.startsWith('map try ')) {
      const hex = cmd.slice(8).toLowerCase();
      if (hex.length !== 284) return '@err expected 284 hex digits\r\n';
      try { K.decode(K.fromHex(hex)); } catch (e) { return '@err ' + e.message + '\r\n'; }
      M.live = hex;
      return '@ok try ' + source() + '\r\n';
    }
    if (cmd === 'map save') { M.saved = M.live; return '@ok save\r\n'; }
    if (cmd === 'map reset') { M.saved = null; M.live = DEFAULT_HEX; return '@ok reset\r\n'; }
    return 'Unknown command: ' + cmd + '\r\n';
  }
  const avail = new Set();
  const D = () => window.NrfDfu;

  class Boot {
    constructor() { this.dec = new (D().SlipDecoder)(); this.expected = 1; this.img = []; this.state = 'idle'; }
    receive(bytes) {
      const out = [];
      for (const f of this.dec.push(bytes)) {
        if (f.length < 6 || D().headerChecksum(f[0], f[1], f[2]) !== f[3] || (f[1] & 15) !== 14) continue;
        const len = ((f[1] >> 4) & 15) | (f[2] << 4);
        if (f.length !== len + 6 || D().crc16(f.subarray(0, len + 4)) !== (f[len + 4] | (f[len + 5] << 8))) continue;
        if ((f[0] & 7) === this.expected) { this.expected = (this.expected + 1) % 8; this.dfu(f.subarray(4, 4 + len)); }
        const b0 = this.expected << 3;
        out.push(Uint8Array.from([0xc0, b0, 0, 0, D().headerChecksum(b0, 0, 0), 0xc0]));
      }
      return out;
    }
    dfu(p) {
      const t = p[0], u32 = (o) => (p[o] | (p[o + 1] << 8) | (p[o + 2] << 16) | (p[o + 3] << 24)) >>> 0;
      if (t === 3) { this.size = u32(16); this.state = 'started'; }
      if (t === 1) { const n = p[12] | (p[13] << 8); this.crc = p[14 + 2 * n] | (p[15 + 2 * n] << 8); this.state = (p[4] | (p[5] << 8)) === 0x52 ? 'receiving' : 'forbidden'; }
      if (t === 4 && this.state === 'receiving') for (let i = 4; i < p.length; i++) this.img.push(p[i]);
      if (t === 5 && this.state === 'receiving') {
        const img = Uint8Array.from(this.img);
        this.state = img.length === this.size && D().crc16(img) === this.crc ? 'activated' : 'crc-fail';
        M.result = { state: this.state, len: img.length, crc: D().crc16(img) };
      }
    }
  }

  class FakePort {
    constructor(pid, kind) { this.info = { usbVendorId: 0x239a, usbProductId: pid }; this.kind = kind; this.dtr = false; }
    getInfo() { return this.info; }
    async open({ baudRate }) {
      if (this.gone) throw new DOMException('Failed to open serial port.', 'NetworkError');
      this.baud = baudRate; this.dtr = true;
      const self = this;
      this.readable = new ReadableStream({ start(c) { self.ctrl = c; } });
      this.writable = new WritableStream({ write(chunk) { self.onWrite(chunk); } });
      if (this.kind === 'boot') M.boot = new Boot();
      M.events.push(this.kind + ' open ' + baudRate);
    }
    async setSignals(s) {
      if (!('dataTerminalReady' in s)) return;
      const was = this.dtr; this.dtr = s.dataTerminalReady;
      if (this.kind === 'app' && this.baud === 1200 && was && !this.dtr) {
        M.events.push('touch1200');
        this.gone = true; avail.delete(this);
        M.bootPort = new FakePort(0x0029, 'boot');
        if (M.scenario === 'auto') setTimeout(() => avail.add(M.bootPort), 700);
      }
    }
    async close() {
      try { this.ctrl.close(); } catch (e) {}
      M.events.push(this.kind + ' close');
      if (this.kind === 'boot' && M.result && M.result.state === 'activated') {
        this.gone = true; avail.delete(this);
        setTimeout(() => avail.add(new FakePort(0x8029, 'app')), 1500);
      }
    }
    onWrite(chunk) {
      if (this.kind === 'boot') {
        const acks = M.boot.receive(chunk);
        setTimeout(() => { for (const a of acks) try { this.ctrl.enqueue(a); } catch (e) {} }, 1);
      } else {
        for (const line of new TextDecoder().decode(chunk).split('\n')) {
          if (!line.trim()) continue;
          const reply = consoleCommand(line.trim());
          // Deliver in two pieces, like USB CDC may, to exercise the page's line assembly,
          // but in order: replies never overlap, as on a real port.
          const bytes = new TextEncoder().encode(reply), cut = Math.min(7, bytes.length);
          const later = (ms, part) => () => new Promise((r) => setTimeout(() => { try { this.ctrl.enqueue(part); } catch (e) {} r(); }, ms));
          this.tx = (this.tx || Promise.resolve()).then(later(5, bytes.slice(0, cut))).then(later(10, bytes.slice(cut)));
        }
      }
    }
  }

  const app = new FakePort(0x8029, 'app');
  avail.add(app);
  const serial = {
    async requestPort() {
      if (M.bootPort && !M.bootPort.gone && M.scenario === 'manual' && M.events.includes('touch1200')) { avail.add(M.bootPort); return M.bootPort; }
      return [...avail][0];
    },
    async getPorts() { return [...avail].filter((p) => p.kind === 'boot' || p !== app || !app.gone); },
    addEventListener() {},
  };
  Object.defineProperty(navigator, 'serial', { value: serial, configurable: true });
}

const exe = process.env.CHROME_PATH ?? '/usr/bin/google-chrome';
const browser = await chromium.launch({ executablePath: exe || undefined, args: ['--no-sandbox'] });

async function run(scenario, theme, width) {
  console.log(`scenario ${scenario} (${theme}, ${width}px)`);
  const ctx = await browser.newContext({ viewport: { width, height: 1000 }, colorScheme: theme, acceptDownloads: true });
  const page = await ctx.newPage();
  const errors = [];
  page.on('pageerror', (e) => errors.push(e.message));
  page.on('console', (m) => { if (m.type() === 'error') errors.push(m.text()); });
  await page.addInitScript(fakeSerial, scenario);
  await page.goto(url);
  await page.waitForFunction(() => document.getElementById('fwName').textContent.startsWith('RC003 Bridge'));
  check((await page.textContent('#fwMeta')).includes('CRC16 0x1153'), 'built-in firmware loaded and verified');
  await page.screenshot({ path: `${shots}/${scenario}-${theme}-${width}-ready.png`, fullPage: true });

  await page.click('#flashBtn');
  if (scenario === 'manual') {
    await page.waitForSelector('#bootPrompt.show', { timeout: 15000 });
    check(true, 'asks for the bootloader port when it is not visible');
    await page.screenshot({ path: `${shots}/${scenario}-${theme}-${width}-prompt.png` });
    await page.click('#bootBtn');
  }
  await page.waitForFunction(() => document.getElementById('stLabel').textContent === 'Writing firmware', null, { timeout: 20000 });
  await page.screenshot({ path: `${shots}/${scenario}-${theme}-${width}-writing.png` });
  await page.waitForFunction(() => document.getElementById('stLabel').textContent === 'Done', null, { timeout: 60000 });
  const res = await page.evaluate(() => window.__mock.result);
  check(res && res.state === 'activated' && res.len === 144916 && res.crc === 0x1153, 'bootloader received the exact image: ' + JSON.stringify(res));
  const events = await page.evaluate(() => window.__mock.events);
  check(events.includes('app open 1200') && events.includes('touch1200') && events.includes('boot open 115200'), 'touch then bootloader port: ' + events.join(', '));
  check((await page.textContent('#log')).includes('running the new firmware'), 'detects the firmware starting');
  check(await page.isVisible('#pairBox'), 'shows the pairing step');
  await page.screenshot({ path: `${shots}/${scenario}-${theme}-${width}-done.png`, fullPage: true });
  check(errors.length === 0, 'no page errors ' + JSON.stringify(errors));
  await ctx.close();
}

async function files() {
  console.log('file loading + console');
  const ctx = await browser.newContext({ viewport: { width: 1280, height: 1000 } });
  const page = await ctx.newPage();
  await page.addInitScript(fakeSerial, 'auto');
  await page.goto(url);
  await page.waitForFunction(() => document.getElementById('fwName').textContent.startsWith('RC003 Bridge'));
  await page.setInputFiles('#fwFile', `${fx}/sd_package.zip`);
  await page.waitForFunction(() => document.getElementById('fwErr').textContent.length > 0);
  check(/only writes applications/.test(await page.textContent('#fwErr')), 'SoftDevice package refused in the UI');
  await page.setInputFiles('#fwFile', `${fx}/app.uf2`);
  await page.waitForFunction(() => document.getElementById('fwName').textContent === 'app.uf2');
  check((await page.textContent('#fwMeta')).startsWith('UF2'), 'UF2 accepted');
  const [dl] = await Promise.all([page.waitForEvent('download'), page.click('#fwSaveUf2')]);
  check(dl.suggestedFilename() === 'app.uf2', 'Save as .uf2 offers a download');
  await page.click('#fwBuiltin');
  await page.click('#conBtn');
  await page.waitForFunction(() => document.getElementById('con').textContent.includes('BLE state'));
  check(true, 'console connects and shows status');
  await page.click('[data-cmd=forget]');
  check((await page.textContent('[data-cmd=forget]')) === 'Really forget?', 'forget asks for confirmation');
  await ctx.close();
}

async function mapping(theme, width) {
  console.log(`button mapping (${theme}, ${width}px)`);
  const ctx = await browser.newContext({ viewport: { width, height: 1000 }, colorScheme: theme, acceptDownloads: true });
  const page = await ctx.newPage();
  const errors = [];
  page.on('pageerror', (e) => errors.push(e.message));
  page.on('console', (m) => { if (m.type() === 'error') errors.push(m.text()); });
  await page.addInitScript(fakeSerial, 'auto');
  await page.goto(url);
  await page.waitForFunction(() => document.getElementById('fwName').textContent.startsWith('RC003 Bridge'));
  check(await page.isDisabled('#mapTry') && await page.isDisabled('#mapSave'), 'map actions disabled before connecting');

  const row = (i) => `.maprow[data-i="${i}"]`;
  const tapSel = (i) => `${row(i)} .mcell:nth-child(2) .act > select`;
  const holdSel = (i) => `${row(i)} .mcell:nth-child(3) .act > select`;
  const keySel = (i, slot) => `${row(i)} .mcell:nth-child(${slot}) .keyed select`;
  const chip = (i, slot, n) => `${row(i)} .mcell:nth-child(${slot}) .keyed .chip:nth-child(${n})`;
  const ms = (i) => `${row(i)} input[type=number]`;
  const mock = () => page.evaluate(() => ({ live: window.__mock.live, saved: window.__mock.saved, cmds: window.__mock.cmds }));
  const liveMap = async () => page.evaluate(() => window.RcKeymap.decode(window.RcKeymap.fromHex(window.__mock.live)));
  const state = () => page.textContent('#mapState');

  await page.click('#mapRead');
  await page.waitForFunction(() => document.querySelectorAll('.maprow[data-i]').length === 13);
  check(/default map built into the firmware/.test(await state()), 'reads the map and its source: ' + await state());
  check((await mock()).cmds.join(',') === 'status,version,map get', 'probe sends status, version, map get');
  check(await page.inputValue(tapSel(0)) === 'c226' && await page.inputValue(holdSel(0)) === 'y2' && await page.inputValue(ms(0)) === '1500', 'Power row: Mute / hold Sleep 1500 ms');
  check(await page.inputValue(tapSel(7)) === 'key' && await page.inputValue(keySel(7, 2)) === '7' && await page.getAttribute(chip(7, 2, 4), 'aria-pressed') === 'true', 'Home row: Win + D in the key editor');
  check(await page.isHidden(ms(5)) && await page.isDisabled(ms(5)), 'hold time hidden without a hold action');
  check((await page.textContent('#con')).includes('@map 52434b4d0101…') || (await page.textContent('#con')).includes('@map 52434b4d010d…'), 'console shows the reply shortened');
  check(await page.isDisabled('#mapTry'), 'Try disabled while nothing changed');
  await page.screenshot({ path: `${shots}/mapping-${theme}-${width}-loaded.png`, fullPage: true });

  // TV -> F11 via a shortcut preset; Back -> hold Esc; Mic -> Right Alt + , built by hand
  await page.selectOption(tapSel(9), 's7');
  check(await page.inputValue(tapSel(9)) === 'key' && await page.inputValue(keySel(9, 2)) === '68', 'preset switches to the key editor with F11');
  check(await page.getAttribute(row(9), 'class').then((c) => c.includes('changed')), 'changed row is marked');
  await page.selectOption(holdSel(6), 'key');
  check(await page.inputValue(ms(6)) === '600', 'adding a hold action fills in 600 ms');
  check(/Pick a key/.test(await page.textContent(`${row(6)} .merr`)) && await page.isDisabled('#mapTry'), 'an empty key is flagged and blocks Try');
  await page.selectOption(keySel(6, 3), '41');
  check(await page.textContent(`${row(6)} .merr`) === '' && !(await page.isDisabled('#mapTry')), 'choosing Esc clears the error');
  await page.selectOption(tapSel(12), 'key');
  check(await page.inputValue(keySel(12, 2)) === '11' && await page.getAttribute(chip(12, 2, 4), 'aria-pressed') === 'true', 'switching to the key editor keeps Win + H');
  await page.click(chip(12, 2, 4));
  check(await page.getAttribute(chip(12, 2, 4), 'aria-pressed') === 'false', 'one click turns Win off');
  await page.click(chip(12, 2, 3), { modifiers: ['Shift'] });
  check(await page.textContent(chip(12, 2, 3)) === 'Right Alt', 'Shift-click on Alt selects Right Alt');
  await page.selectOption(keySel(12, 2), '54');
  await page.fill(ms(6), '50');
  check(/between 100 and 10000/.test(await page.textContent(`${row(6)} .merr`)), 'hold time out of range is flagged');
  await page.fill(ms(6), '800');
  await page.screenshot({ path: `${shots}/mapping-${theme}-${width}-edited.png`, fullPage: true });

  await page.click('#mapTry');
  await page.waitForFunction(() => /Trying the new map/.test(document.getElementById('mapState').textContent));
  let m = await liveMap();
  check(m[9].tap.kind === 'key' && m[9].tap.code === 0x44 && m[9].tap.mods === 0, 'board runs TV = F11');
  check(m[6].tap.code === 0x224 && m[6].hold.code === 0x29 && m[6].holdMs === 800, 'board runs Back = Back / hold 800 ms Esc');
  check(m[12].tap.code === 0x36 && m[12].tap.mods === 0x40, 'board runs Mic = Right Alt + ,');
  check(await page.isDisabled('#mapTry') && !(await page.isDisabled('#mapSave')), 'after Try: nothing to try, Save offered');
  await page.click('#mapSave');
  await page.waitForFunction(() => /^Saved/.test(document.getElementById('mapState').textContent));
  check((await mock()).saved === (await mock()).live, 'Save stores the tried map');
  check(await page.isDisabled('#mapSave'), 'Save disabled once saved');

  // Record a combination from the keyboard, then undo it
  await page.selectOption(tapSel(8), 'key');
  await page.click(`${row(8)} .mcell:nth-child(2) .rec`);
  await page.keyboard.down('Control'); await page.keyboard.down('Shift'); await page.keyboard.press('KeyK');
  await page.keyboard.up('Shift'); await page.keyboard.up('Control');
  check(await page.inputValue(keySel(8, 2)) === '14' && await page.getAttribute(chip(8, 2, 1), 'aria-pressed') === 'true' && await page.getAttribute(chip(8, 2, 2), 'aria-pressed') === 'true', 'Record captures Ctrl + Shift + K');
  await page.click(`${row(8)} .mcell:nth-child(2) .rec`);
  await page.keyboard.press('MediaPlayPause');
  check(await page.inputValue(tapSel(8)) === 'c205', 'Record turns a keyboard media key into a media action');
  await page.selectOption(tapSel(8), 'key');
  await page.focus(`${row(8)} .mcell:nth-child(2) .rec`);
  await page.keyboard.press('Space');   // start recording from the keyboard
  await page.keyboard.press('Space');   // record Space; its keyup must not restart recording
  check(await page.inputValue(keySel(8, 2)) === '44' && await page.textContent(`${row(8)} .mcell:nth-child(2) .rec`) === 'Record', 'Record works from the keyboard and can record Space');
  await page.click('#mapUndo');
  check(await page.inputValue(tapSel(8)) === 'key' && await page.inputValue(keySel(8, 2)) === '101', 'Undo restores Menu = Context menu');

  const [dl] = await Promise.all([page.waitForEvent('download'), page.click('#mapExport')]);
  const exported = JSON.parse(readFileSync(await dl.path(), 'utf8'));
  check(dl.suggestedFilename() === 'rc003-buttons.json' && exported.buttons[9].tap.label === 'F11', 'Export writes readable JSON');

  await page.click('#mapReset');
  check(await page.textContent('#mapReset') === 'Really reset?', 'Reset asks for confirmation');
  await page.click('#mapReset');
  await page.waitForFunction(() => /saved map was deleted/.test(document.getElementById('mapState').textContent));
  check((await mock()).saved === null && await page.inputValue(tapSel(9)) === 'c205', 'Reset deletes the saved map and shows the defaults');

  await page.setInputFiles('#mapImport', await dl.path());
  await page.waitForFunction(() => /Loaded/.test(document.getElementById('mapState').textContent));
  check(await page.inputValue(keySel(9, 2)) === '68' && !(await page.isDisabled('#mapTry')), 'Import loads the file as edits');
  await page.click('#mapSave');
  await page.waitForFunction(() => /^Saved/.test(document.getElementById('mapState').textContent));
  m = await liveMap();
  check(m[9].tap.code === 0x44 && (await mock()).saved === (await mock()).live, 'Save sends and stores imported edits in one go');
  const bad = Buffer.from('{"format":"rc003-bridge-keymap","version":1,"buttons":[]}');
  await page.setInputFiles('#mapImport', { name: 'bad.json', mimeType: 'application/json', buffer: bad });
  await page.waitForFunction(() => /Could not import/.test(document.getElementById('mapState').textContent));
  check(true, 'a broken import file is refused: ' + await state());

  // Disconnect keeps the edits
  await page.selectOption(tapSel(1), 'none');
  await page.click('#conBtn');
  check(/Disconnected. Your edits are kept/.test(await state()) && await page.isDisabled('#mapTry'), 'disconnect keeps edits and disables sending');
  await page.screenshot({ path: `${shots}/mapping-${theme}-${width}-done.png`, fullPage: true });
  check(errors.length === 0, 'no page errors ' + JSON.stringify(errors));
  await ctx.close();
}

async function oldFirmware() {
  console.log('board with firmware 0.1.0');
  const ctx = await browser.newContext({ viewport: { width: 1280, height: 1000 } });
  const page = await ctx.newPage();
  await page.addInitScript(fakeSerial, 'oldfw');
  await page.goto(url);
  await page.waitForFunction(() => document.getElementById('fwName').textContent.startsWith('RC003 Bridge'));
  await page.click('#mapRead');
  await page.waitForFunction(() => /older than 0.2.0/.test(document.getElementById('mapState').textContent));
  check((await page.textContent('#mapState')).includes('built-in firmware (0.2.1)'), 'old firmware: tells you to flash once');
  check(await page.$$eval('.maprow[data-i]', (r) => r.length) === 0 && await page.isDisabled('#mapReset'), 'old firmware: no table, no actions');
  await ctx.close();
}

try {
  await mapping('light', 1280);
  await mapping('dark', 390);
  await oldFirmware();
  await run('auto', 'light', 1280);
  await run('manual', 'dark', 390);
  await files();
} finally {
  await browser.close();
}
console.log(`\n${checks} checks, ${failed} failed`);
process.exit(failed ? 1 : 0);
