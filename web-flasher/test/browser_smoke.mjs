// End-to-end smoke test of index.html in real Chrome with a simulated board.
//   node browser_smoke.mjs <url> <screenshot-dir> <fixtures-dir>
// The fake navigator.serial models: app port (239A:8029) -> 1200-baud touch -> bootloader
// port (239A:0029) running the same mock bootloader rules as test_dfu.mjs -> app port back.
import { createRequire } from 'node:module';
import { execSync } from 'node:child_process';

// Use a local playwright if installed, else the global one (npm i -g playwright).
const require = createRequire(import.meta.url);
let pw;
try { pw = require('playwright'); } catch { pw = require(execSync('npm root -g').toString().trim() + '/playwright'); }
const { chromium } = pw;

const [url, shots, fx] = process.argv.slice(2);
let checks = 0, failed = 0;
const check = (c, m) => { checks++; if (!c) { failed++; console.log('  FAIL', m); } else console.log('  ok', m); };

function fakeSerial(scenario) {
  const M = (window.__mock = { scenario, boot: null, events: [] });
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
        const text = new TextDecoder().decode(chunk);
        if (text.includes('status')) setTimeout(() => this.ctrl.enqueue(new TextEncoder().encode('RC003 Bridge 0.1.0\nBLE state     : scanning\n')), 5);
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

const browser = await chromium.launch({ executablePath: '/usr/bin/google-chrome', args: ['--no-sandbox'] });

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
  check((await page.textContent('#fwMeta')).includes('CRC16 0xD023'), 'built-in firmware loaded and verified');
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
  check(res && res.state === 'activated' && res.len === 136868 && res.crc === 0xd023, 'bootloader received the exact image: ' + JSON.stringify(res));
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

try {
  await run('auto', 'light', 1280);
  await run('manual', 'dark', 390);
  await files();
} finally {
  await browser.close();
}
console.log(`\n${checks} checks, ${failed} failed`);
process.exit(failed ? 1 : 0);
