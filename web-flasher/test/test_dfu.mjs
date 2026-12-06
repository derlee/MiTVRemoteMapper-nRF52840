// Node tests for src/nrf-dfu.js
//   node test_dfu.mjs <fixtures-dir> <nrfutil_stream.bin>
import { createRequire } from 'node:module';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';

const require = createRequire(import.meta.url);
const D = require('../src/nrf-dfu.js');

const [fx, streamPath] = process.argv.slice(2);
const file = (n) => new Uint8Array(readFileSync(join(fx, n)));
let checks = 0, failed = 0;
const check = (cond, msg) => { checks++; if (!cond) { failed++; console.log('  FAIL', msg); } };
const eq = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
async function rejects(promiseFn, re, msg) {
  try { await promiseFn(); check(false, msg + ' (did not throw)'); }
  catch (e) { check(e instanceof D.DfuError && re.test(e.message), msg + ' -> ' + e.message); }
}
const test = async (name, fn) => { console.log(name); await fn(); };

const BIN = file('app.bin'), DAT = file('app.dat');

// ---------------------------------------------------------------------------------------
await test('crc16 and init packet match adafruit-nrfutil', () => {
  check(D.crc16(BIN) === D.parseInitPacket(DAT).crc, 'crc16(bin) == crc in .dat');
  check(eq(D.makeInitPacket(BIN), DAT), 'generated init packet == genpkg .dat');
  check(D.crc16(new TextEncoder().encode('123456789')) === 0x29b1, 'CRC-16/CCITT-FALSE check value');
  check(D.crc32(new TextEncoder().encode('123456789')) === 0xcbf43926, 'CRC-32 check value');
});

await test('HCI packet stream is byte-identical to adafruit-nrfutil', async () => {
  const sent = [];
  const queue = [];
  const io = {
    clearFrames() { queue.length = 0; },
    async write(pkt) {
      sent.push(pkt);
      const seq = pkt[1] === 0xdb ? (pkt[2] === 0xdc ? 0xc0 : 0xdb) & 7 : pkt[1] & 7;
      const b0 = ((seq + 1) % 8) << 3;
      queue.push(Uint8Array.from([b0, 0, 0, D.headerChecksum(b0, 0, 0)]));
    },
    async waitFrame() { return queue.shift() || null; },
  };
  const s = new D.DfuSession(io, { sleep: async () => {} });
  await s.run(BIN, DAT);
  const ours = Uint8Array.from(sent.flatMap((p) => [...p]));
  const theirs = new Uint8Array(readFileSync(streamPath));
  check(sent.length === Math.ceil(BIN.length / D.DFU_PACKET_MAX_SIZE) + 3, 'packet count ' + sent.length + ' (start, init, data..., stop)');
  check(ours.length === theirs.length, 'stream length ' + ours.length + ' vs ' + theirs.length);
  check(eq(ours, theirs), 'every byte identical');
});

await test('loaders: zip (stored + deflated), uf2, hex, bin', async () => {
  const z = await D.loadFirmware('RC003Bridge.zip', file('app.zip'));
  check(eq(z.image, BIN) && eq(z.dat, DAT), 'stored zip -> bin + dat');
  const zd = await D.loadFirmware('x.zip', file('app_deflated.zip'));
  check(eq(zd.image, BIN) && eq(zd.dat, DAT), 'deflated zip -> bin + dat');

  const u = await D.loadFirmware('x.uf2', file('app.uf2'));
  check(eq(u.image.subarray(0, BIN.length), BIN), 'uf2 image starts with the exact bin');
  check(u.image.length - BIN.length < 256, 'uf2 adds at most one padded block (' + (u.image.length - BIN.length) + ')');
  check(D.parseInitPacket(u.dat).crc === D.crc16(u.image), 'uf2 init packet CRC matches its image');
  check(eq(D.parseInitPacket(u.dat).sdReq, [0xb6]), 'uf2 init packet requires S140 6.1.1');

  const h = await D.loadFirmware('x.hex', file('app.hex'));
  check(eq(h.image, BIN), 'hex image == bin');
  const b = await D.loadFirmware('x.bin', BIN);
  check(eq(b.dat, DAT), 'bin -> same init packet as genpkg');
});

await test('loaders refuse dangerous or broken files', async () => {
  await rejects(() => D.loadFirmware('x.zip', file('sd_package.zip')), /softdevice/i, 'SoftDevice package');
  await rejects(() => D.loadFirmware('x.zip', file('dat_mismatch.zip')), /CRC does not match/, 'init CRC mismatch');
  await rejects(() => D.loadFirmware('x.zip', file('bad_crc.zip')), /Damaged/, 'zip CRC-32 mismatch');
  await rejects(() => D.loadFirmware('x.uf2', file('wrongfam.uf2')), /different chip/, 'wrong UF2 family');
  await rejects(() => D.loadFirmware('x.hex', file('lowbase.hex')), /not at the application start/, 'image below 0x26000');
  await rejects(() => D.loadFirmware('x.bin', file('garbage.bin')), /vector table/, 'random bytes');
  await rejects(() => D.loadFirmware('x.exe', BIN), /Unsupported file type/, 'unknown extension');
  await rejects(() => D.loadFirmware('x.zip', BIN), /Not a valid \.zip/, 'bin renamed to zip');
  await rejects(() => D.loadFirmware('x.uf2', BIN.subarray(0, 1000)), /Not a valid \.uf2/, 'truncated uf2');
});

// ---------------------------------------------------------------------------------------
// Mock bootloader: hci_transport.c (seq / CRC / ACK rules) + dfu_init.c checks
// ---------------------------------------------------------------------------------------
class MockBootloader {
  constructor(faults = {}) {
    this.dec = new D.SlipDecoder();
    this.expected = 1;          // INITIAL_ACK_NUMBER_EXPECTED
    this.faults = faults;       // { dropAckAt:Set, corruptAt:Set, silentAfter:number }
    this.rx = 0;                // valid packets received (incl. duplicates)
    this.image = [];
    this.state = 'idle';
    this.duplicates = 0;
  }
  ack() {
    const b0 = this.expected << 3;
    return Uint8Array.from([b0, 0, 0, D.headerChecksum(b0, 0, 0)]);
  }
  receive(bytes) {
    const out = [];
    for (let f of this.dec.push(bytes)) {
      const n = this.rx++;
      if (this.faults.silentAfter !== undefined && n >= this.faults.silentAfter) continue;
      if (this.faults.corruptAt && this.faults.corruptAt.delete(n)) { f = f.slice(); f[6] ^= 0xff; }
      if (f.length < 6 || D.headerChecksum(f[0], f[1], f[2]) !== f[3]) continue;
      if (!(f[0] & 0x80) || !(f[0] & 0x40) || (f[1] & 0x0f) !== 14) continue;
      const len = ((f[1] >> 4) & 0x0f) | (f[2] << 4);
      if (f.length !== 4 + len + 2) continue;
      if (D.crc16(f.subarray(0, f.length - 2)) !== (f[f.length - 2] | (f[f.length - 1] << 8))) continue;
      const seq = f[0] & 7;
      if (seq === this.expected) {
        this.expected = (this.expected + 1) % 8;
        this.dfu(f.subarray(4, 4 + len));
      } else {
        this.duplicates++;
      }
      if (this.faults.dropAckAt && this.faults.dropAckAt.delete(n)) continue;
      out.push(Uint8Array.from([0xc0, ...this.ack(), 0xc0]));
    }
    return out;
  }
  dfu(p) {
    const type = p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24);
    const u32 = (o) => (p[o] | (p[o + 1] << 8) | (p[o + 2] << 16) | (p[o + 3] << 24)) >>> 0;
    if (type === 3) {
      if (u32(4) !== 4 || u32(8) || u32(12)) throw new Error('mock: unexpected start ' + [u32(4), u32(8), u32(12)]);
      this.appSize = u32(16); this.state = 'started';
    } else if (type === 1) {
      const init = p.subarray(4);
      const dt = init[0] | (init[1] << 8), n = init[8] | (init[9] << 8);
      const sds = []; for (let i = 0; i < n; i++) sds.push(init[10 + 2 * i] | (init[11 + 2 * i] << 8));
      const ext = init.subarray(10 + 2 * n);
      if (dt !== 0x52) this.state = 'forbidden';
      else if (!sds.some((s) => s === 0xfffe || s === 0xb6)) this.state = 'invalid-sd';
      else if (ext.length < 2) this.state = 'bad-length';
      else { this.crc = ext[0] | (ext[1] << 8); this.state = 'receiving'; }
    } else if (type === 4) {
      if (this.state === 'receiving') this.image.push(...p.subarray(4));
    } else if (type === 5 && this.state === 'receiving') {
      const img = Uint8Array.from(this.image);
      this.state = img.length === this.appSize && D.crc16(img) === this.crc ? 'activated' : 'crc-fail';
      this.final = img;
    }
  }
}

function mockIo(boot) {
  const frames = [];
  let waiter = null;
  const deliver = (f) => { if (waiter) { const w = waiter; waiter = null; w(f); } else frames.push(f); };
  const dec = new D.SlipDecoder();
  return {
    clearFrames() { frames.length = 0; },
    async write(pkt) {
      const acks = boot.receive(pkt);
      setTimeout(() => { for (const a of acks) for (const f of dec.push(a)) deliver(f); }, 0);
    },
    waitFrame(ms) {
      if (frames.length) return Promise.resolve(frames.shift());
      return new Promise((resolve) => {
        const t = setTimeout(() => { waiter = null; resolve(null); }, ms);
        waiter = (f) => { clearTimeout(t); resolve(f); };
      });
    },
  };
}

const quick = { sleep: async () => {}, ackTimeoutMs: 40 };

await test('full DFU into the mock bootloader', async () => {
  const boot = new MockBootloader();
  const progress = [];
  await new D.DfuSession(mockIo(boot), { ...quick, onProgress: (p) => progress.push(p) }).run(BIN, DAT);
  check(boot.state === 'activated', 'bootloader state ' + boot.state);
  check(eq(boot.final, BIN), 'flashed image == bin');
  check(progress.at(-1).stage === 'activate' && progress.some((p) => p.stage === 'erase'), 'progress stages');
});

await test('lost ACKs and corrupted packets are retried safely', async () => {
  const boot = new MockBootloader({ dropAckAt: new Set([0, 5, 100]), corruptAt: new Set([2, 50, 200]) });
  const s = new D.DfuSession(mockIo(boot), quick);
  await s.run(BIN, DAT);
  check(boot.state === 'activated' && eq(boot.final, BIN), 'image intact after faults (' + boot.state + ')');
  check(s.retries === 6, 'six retries (' + s.retries + ')');
  check(boot.duplicates === 3, 'duplicates discarded by the bootloader (' + boot.duplicates + ')');
});

await test('init packets the bootloader would refuse are caught by the mock', async () => {
  const boot = new MockBootloader();
  const wrong = D.makeInitPacket(BIN, { sdReq: [0x0123] });
  await new D.DfuSession(mockIo(boot), quick).run(BIN, wrong);
  check(boot.state === 'invalid-sd', 'wrong SoftDevice requirement rejected (' + boot.state + ')');
});

await test('a board that stops answering produces a clear error', async () => {
  const boot = new MockBootloader({ silentAfter: 10 });
  await rejects(() => new D.DfuSession(mockIo(boot), quick).run(BIN, DAT), /stopped answering during data packet/, 'timeout');
});

await test('SLIP decoder handles split chunks, escapes and noise', () => {
  const pkt = D.hciPacket(3, [0xc0, 0xdb, 1, 2]);
  const dec = new D.SlipDecoder();
  const frames = [];
  const noisy = Uint8Array.from([0x55, 0x66, ...pkt, 0xc0, ...pkt]);
  for (let i = 0; i < noisy.length; i += 3) frames.push(...dec.push(noisy.subarray(i, i + 3)));
  check(frames.length === 2, 'two frames (' + frames.length + ')');
  check(eq(frames[0].subarray(4, 8), [0xc0, 0xdb, 1, 2]), 'escaped bytes restored');
  check(D.parseAck(Uint8Array.from([0x10, 0, 0, 0xf0])) === 2, 'ack number parsed');
  check(D.parseAck(Uint8Array.from([0x10, 0, 0, 0x00])) === -1, 'bad header checksum rejected');
});

await test('timing matches adafruit-nrfutil', () => {
  // adafruit-nrfutil: (int(size / 4096) + 1) pages x 89.7 ms
  check(Math.abs(D.DfuSession.eraseWaitMs(136868) - 34 * 89.7) < 1e-6, 'erase wait (136868 bytes = 34 pages)');
  check(Math.abs(D.DfuSession.eraseWaitMs(BIN.length) - (Math.floor(BIN.length / 4096) + 1) * 89.7) < 1e-6, 'erase wait for the fixture');
  check(D.DfuSession.eraseWaitMs(1000) === 500, 'erase wait floor 0.5 s');
});

console.log(`\n${checks} checks, ${failed} failed`);
process.exit(failed ? 1 : 0);
