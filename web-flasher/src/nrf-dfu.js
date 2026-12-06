/*
 * nrf-dfu.js -- Adafruit nRF52 bootloader serial DFU, in plain JavaScript.
 *
 * Speaks the same protocol as adafruit-nrfutil (`dfu serial`): Nordic SDK 11 legacy DFU
 * carried in SLIP-framed HCI packets (hci_transport.c), plus the loaders needed to turn a
 * firmware file into an application image and its 14-byte init packet.
 *
 * No browser APIs except DecompressionStream (deflated .zip only). The same file runs in
 * the flasher page and in the Node tests (module.exports at the bottom).
 */
(function (root) {
  'use strict';

  // ---- Constants -----------------------------------------------------------------------
  const ADAFRUIT_DEVICE_TYPE = 0x0052;
  const SD_S140_6_1_1 = 0x00b6;
  const SD_ANY = 0xfffe;
  const APP_START = 0x26000;               // application start with S140 6.1.1
  const APP_MAX_SIZE = 815104;             // Feather nRF52840 / Pro Micro upload.maximum_size
  const UF2_FAMILY_NRF52840 = 0xada52840;

  const DFU_INIT_PACKET = 1;
  const DFU_START_PACKET = 3;
  const DFU_DATA_PACKET = 4;
  const DFU_STOP_DATA_PACKET = 5;
  const DFU_UPDATE_MODE_APP = 4;

  const HCI_PACKET_TYPE = 14;              // vendor specific, reliable, with CRC
  const DFU_PACKET_MAX_SIZE = 512;
  const FLASH_PAGE_SIZE = 4096;
  const FLASH_PAGE_ERASE_MS = 89.7;
  const FLASH_PAGE_WRITE_MS = (FLASH_PAGE_SIZE / 4) * 0.1; // 102.4 ms

  // ---- Small helpers ---------------------------------------------------------------------
  const u16le = (v) => [v & 0xff, (v >>> 8) & 0xff];
  const u32le = (v) => [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];
  const rd16 = (b, o) => b[o] | (b[o + 1] << 8);
  const rd32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
  const hex = (v, w = 4) => '0x' + v.toString(16).toUpperCase().padStart(w, '0');
  const concat = (parts) => {
    const n = parts.reduce((a, p) => a + p.length, 0);
    const out = new Uint8Array(n);
    let o = 0;
    for (const p of parts) { out.set(p, o); o += p.length; }
    return out;
  };

  class DfuError extends Error {
    constructor(message, hint) { super(message); this.name = 'DfuError'; this.hint = hint || ''; }
  }

  // ---- CRC16 (identical to nordicsemi.dfu.crc16 / bootloader crc16_compute) -------------
  function crc16(data, crc = 0xffff) {
    for (let i = 0; i < data.length; i++) {
      crc = ((crc >>> 8) & 0xff) | ((crc << 8) & 0xff00);
      crc ^= data[i];
      crc ^= (crc & 0xff) >>> 4;
      crc ^= (crc << 12) & 0xffff;
      crc ^= ((crc & 0xff) << 5) & 0xffff;
    }
    return crc & 0xffff;
  }

  // ---- CRC32 (zip integrity) -------------------------------------------------------------
  let CRC32_TABLE = null;
  function crc32(data) {
    if (!CRC32_TABLE) {
      CRC32_TABLE = new Uint32Array(256);
      for (let n = 0; n < 256; n++) {
        let c = n;
        for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
        CRC32_TABLE[n] = c >>> 0;
      }
    }
    let c = 0xffffffff;
    for (let i = 0; i < data.length; i++) c = CRC32_TABLE[(c ^ data[i]) & 0xff] ^ (c >>> 8);
    return (c ^ 0xffffffff) >>> 0;
  }

  // ---- SLIP / HCI ------------------------------------------------------------------------
  function slipEscape(bytes) {
    const out = [];
    for (const b of bytes) {
      if (b === 0xc0) out.push(0xdb, 0xdc);
      else if (b === 0xdb) out.push(0xdb, 0xdd);
      else out.push(b);
    }
    return out;
  }

  function headerChecksum(b0, b1, b2) { return (~(b0 + b1 + b2) + 1) & 0xff; }

  // One reliable HCI packet, SLIP framed: C0 [hdr(4) payload crc16(2)]escaped C0
  function hciPacket(seq, payload) {
    const len = payload.length;
    const b0 = seq | (((seq + 1) % 8) << 3) | (1 << 6) | (1 << 7);
    const b1 = HCI_PACKET_TYPE | ((len & 0x0f) << 4);
    const b2 = (len & 0x0ff0) >>> 4;
    const body = [b0, b1, b2, headerChecksum(b0, b1, b2), ...payload];
    const crc = crc16(body);
    body.push(crc & 0xff, (crc >>> 8) & 0xff);
    return Uint8Array.from([0xc0, ...slipEscape(body), 0xc0]);
  }

  // Splits a byte stream into SLIP frames (unescaped, delimiters removed).
  class SlipDecoder {
    constructor() { this.buf = []; this.esc = false; this.inFrame = false; }
    push(chunk) {
      const frames = [];
      for (const b of chunk) {
        if (b === 0xc0) {
          if (this.buf.length) frames.push(Uint8Array.from(this.buf));
          this.buf = []; this.esc = false; this.inFrame = true;
        } else if (!this.inFrame) {
          // noise before the first delimiter
        } else if (this.esc) {
          this.buf.push(b === 0xdc ? 0xc0 : b === 0xdd ? 0xdb : b);
          this.esc = false;
        } else if (b === 0xdb) {
          this.esc = true;
        } else {
          this.buf.push(b);
        }
      }
      return frames;
    }
  }

  // Returns the acknowledgement number of a bootloader ACK frame, or -1 if it is not one.
  function parseAck(frame) {
    if (frame.length < 4) return -1;
    if (headerChecksum(frame[0], frame[1], frame[2]) !== frame[3]) return -1;
    if ((frame[1] & 0x0f) !== 0) return -1;  // packet type 0 = ACK
    return (frame[0] >>> 3) & 0x07;
  }

  // ---- Init packet (dfu_version 0.5, as written by `adafruit-nrfutil dfu genpkg`) ---------
  function makeInitPacket(image, opts = {}) {
    const deviceType = opts.deviceType ?? ADAFRUIT_DEVICE_TYPE;
    const deviceRev = opts.deviceRev ?? 0xffff;
    const appVersion = opts.appVersion ?? 0xffffffff;
    const sdReq = opts.sdReq ?? [SD_S140_6_1_1];
    return Uint8Array.from([
      ...u16le(deviceType), ...u16le(deviceRev), ...u32le(appVersion),
      ...u16le(sdReq.length), ...sdReq.flatMap(u16le),
      ...u16le(crc16(image)),
    ]);
  }

  function parseInitPacket(dat) {
    if (dat.length < 12) throw new DfuError('The .dat init packet is too short.');
    const deviceType = rd16(dat, 0), deviceRev = rd16(dat, 2), appVersion = rd32(dat, 4);
    const n = rd16(dat, 8);
    if (dat.length < 10 + 2 * n + 2) throw new DfuError('The .dat init packet is truncated.');
    const sdReq = [];
    for (let i = 0; i < n; i++) sdReq.push(rd16(dat, 10 + 2 * i));
    return { deviceType, deviceRev, appVersion, sdReq, crc: rd16(dat, 10 + 2 * n) };
  }

  // ---- ZIP (stored or deflated) ----------------------------------------------------------
  async function inflateRaw(data) {
    if (typeof DecompressionStream === 'undefined') {
      throw new DfuError('This browser cannot unpack compressed .zip files.',
        'Use a current Chrome or Edge, or flash the .uf2 / .hex instead.');
    }
    const stream = new Blob([data]).stream().pipeThrough(new DecompressionStream('deflate-raw'));
    return new Uint8Array(await new Response(stream).arrayBuffer());
  }

  async function readZip(buf) {
    const b = buf instanceof Uint8Array ? buf : new Uint8Array(buf);
    let eocd = -1;
    for (let i = b.length - 22; i >= Math.max(0, b.length - 65557); i--) {
      if (rd32(b, i) === 0x06054b50) { eocd = i; break; }
    }
    if (eocd < 0) throw new DfuError('Not a valid .zip file.');
    const count = rd16(b, eocd + 10);
    let p = rd32(b, eocd + 16);
    const files = new Map();
    for (let i = 0; i < count; i++) {
      if (rd32(b, p) !== 0x02014b50) throw new DfuError('Corrupt .zip central directory.');
      const method = rd16(b, p + 10), crc = rd32(b, p + 16);
      const csize = rd32(b, p + 20), usize = rd32(b, p + 24);
      const nlen = rd16(b, p + 28), xlen = rd16(b, p + 30), clen = rd16(b, p + 32);
      const local = rd32(b, p + 42);
      const name = new TextDecoder().decode(b.subarray(p + 46, p + 46 + nlen));
      p += 46 + nlen + xlen + clen;
      if (name.endsWith('/')) continue;
      if (rd32(b, local) !== 0x04034b50) throw new DfuError('Corrupt .zip entry: ' + name);
      const start = local + 30 + rd16(b, local + 26) + rd16(b, local + 28);
      const raw = b.subarray(start, start + csize);
      let data;
      if (method === 0) data = raw.slice();
      else if (method === 8) data = await inflateRaw(raw);
      else throw new DfuError('Unsupported .zip compression in ' + name);
      if (data.length !== usize || crc32(data) !== crc) throw new DfuError('Damaged file in .zip: ' + name);
      files.set(name, data);
    }
    return files;
  }

  // ---- UF2 / Intel HEX -> contiguous image ----------------------------------------------
  function assemble(chunks, what) {
    if (!chunks.length) throw new DfuError('No flash data found in the ' + what + ' file.');
    chunks.sort((a, b) => a.addr - b.addr);
    const base = chunks[0].addr;
    const end = chunks.reduce((m, c) => Math.max(m, c.addr + c.data.length), 0);
    if (end - base > 4 * 1024 * 1024) throw new DfuError('The ' + what + ' file covers an impossible address range.');
    const img = new Uint8Array(end - base).fill(0xff);
    for (const c of chunks) img.set(c.data, c.addr - base);
    return { base, image: img };
  }

  function parseUf2(buf) {
    const b = buf instanceof Uint8Array ? buf : new Uint8Array(buf);
    if (b.length % 512 !== 0 || b.length === 0) throw new DfuError('Not a valid .uf2 file.');
    const chunks = [];
    let family = null;
    for (let o = 0; o < b.length; o += 512) {
      if (rd32(b, o) !== 0x0a324655 || rd32(b, o + 4) !== 0x9e5d5157 || rd32(b, o + 508) !== 0x0ab16f30) {
        throw new DfuError('Not a valid .uf2 file (bad block at offset ' + o + ').');
      }
      const flags = rd32(b, o + 8), addr = rd32(b, o + 12), size = rd32(b, o + 16);
      if (flags & 0x1) continue;                 // "not main flash"
      if (size > 476) throw new DfuError('Corrupt .uf2 block.');
      if (flags & 0x2000) family = rd32(b, o + 28);
      chunks.push({ addr, data: b.subarray(o + 32, o + 32 + size) });
    }
    if (family !== null && family !== UF2_FAMILY_NRF52840) {
      throw new DfuError('This .uf2 is for a different chip (family ' + hex(family, 8) + ').',
        'Use a file built for the nRF52840 (family 0xADA52840).');
    }
    return assemble(chunks, '.uf2');
  }

  function parseHex(text) {
    const chunks = [];
    let upper = 0;
    const lines = text.split(/\r?\n/);
    for (let n = 0; n < lines.length; n++) {
      const line = lines[n].trim();
      if (!line) continue;
      if (line[0] !== ':' || line.length < 11 || line.length % 2 === 0) throw new DfuError('Bad .hex line ' + (n + 1));
      const rec = [];
      for (let i = 1; i < line.length; i += 2) rec.push(parseInt(line.substr(i, 2), 16));
      if (rec.some(Number.isNaN)) throw new DfuError('Bad .hex line ' + (n + 1));
      if ((rec.reduce((a, v) => a + v, 0) & 0xff) !== 0) throw new DfuError('Checksum error on .hex line ' + (n + 1));
      const len = rec[0], addr = (rec[1] << 8) | rec[2], type = rec[3];
      if (rec.length !== len + 5) throw new DfuError('Bad .hex line ' + (n + 1));
      const data = rec.slice(4, 4 + len);
      if (type === 0) chunks.push({ addr: upper + addr, data: Uint8Array.from(data) });
      else if (type === 1) break;
      else if (type === 2) upper = ((data[0] << 8) | data[1]) << 4;
      else if (type === 4) upper = (((data[0] << 8) | data[1]) << 16) >>> 0;
    }
    return assemble(chunks, '.hex');
  }

  // Refuses anything that is not an application for the S140 6.1.1 layout.
  function checkApplication(base, image) {
    if (base !== APP_START) {
      throw new DfuError('The image starts at ' + hex(base, 5) + ', not at the application start ' + hex(APP_START, 5) + '.',
        'It was built for another SoftDevice layout (or is a bootloader/SoftDevice image). Build it for "Adafruit Feather nRF52840 Express" with S140 6.1.1.');
    }
    if (image.length > APP_MAX_SIZE) throw new DfuError('The image is larger than the application area (' + image.length + ' bytes).');
    if (image.length < 64) throw new DfuError('The image is too small to be firmware.');
    const sp = rd32(image, 0), reset = rd32(image, 4);
    const resetAddr = reset & ~1;
    if (sp < 0x20000000 || sp > 0x20040000 || !(reset & 1) || resetAddr < base || resetAddr >= base + image.length) {
      throw new DfuError('The image does not start with a valid Cortex-M vector table.',
        'This does not look like nRF52840 application firmware.');
    }
  }

  // name: file name (extension decides the format); data: Uint8Array
  async function loadFirmware(name, data) {
    const ext = (name.toLowerCase().match(/\.([a-z0-9]+)$/) || [])[1] || '';
    const warnings = [];
    let image, dat, base = APP_START, format;

    if (ext === 'zip') {
      format = 'DFU package (.zip)';
      const files = await readZip(data);
      const mf = files.get('manifest.json');
      if (!mf) throw new DfuError('The .zip has no manifest.json.', 'Use the .zip produced by the Arduino build (adafruit-nrfutil genpkg).');
      let manifest;
      try { manifest = JSON.parse(new TextDecoder().decode(mf)).manifest; } catch (e) { throw new DfuError('manifest.json is not valid JSON.'); }
      const other = ['softdevice', 'bootloader', 'softdevice_bootloader'].filter((k) => manifest && manifest[k]);
      if (other.length) {
        throw new DfuError('This package would update the ' + other.join(' + ') + '.',
          'This flasher only writes applications. Updating the bootloader or SoftDevice from a browser is not supported.');
      }
      const app = manifest && manifest.application;
      if (!app) throw new DfuError('The package contains no application.');
      image = files.get(app.bin_file);
      dat = files.get(app.dat_file);
      if (!image || !dat) throw new DfuError('The package is missing ' + (!image ? app.bin_file : app.dat_file) + '.');
      if (manifest.dfu_version !== undefined && manifest.dfu_version > 0.5) {
        throw new DfuError('The package uses DFU version ' + manifest.dfu_version + '; the Adafruit bootloader needs 0.5.');
      }
    } else if (ext === 'uf2') {
      format = 'UF2';
      ({ base, image } = parseUf2(data));
    } else if (ext === 'hex' || ext === 'ihex') {
      format = 'Intel HEX';
      ({ base, image } = parseHex(new TextDecoder().decode(data)));
    } else if (ext === 'bin') {
      format = 'raw binary (assumed to start at ' + hex(APP_START, 5) + ')';
      image = data.slice();
    } else {
      throw new DfuError('Unsupported file type ".' + ext + '".', 'Use a .zip DFU package, .uf2, .hex or .bin.');
    }

    checkApplication(base, image);

    if (dat) {
      const ip = parseInitPacket(dat);
      if (ip.deviceType !== ADAFRUIT_DEVICE_TYPE) throw new DfuError('The init packet is for device type ' + hex(ip.deviceType) + ', not Adafruit (0x0052).');
      if (ip.crc !== crc16(image)) throw new DfuError('The init packet CRC does not match the firmware image. The package is damaged.');
      if (!ip.sdReq.includes(SD_S140_6_1_1) && !ip.sdReq.includes(SD_ANY)) {
        warnings.push('The package requires SoftDevice ' + ip.sdReq.map((v) => hex(v)).join('/') + '; the bootloader will refuse it unless your board has that SoftDevice.');
      }
    } else {
      dat = makeInitPacket(image);
    }
    return { name, format, image, dat, crc: crc16(image), size: image.length, warnings };
  }

  // ---- DFU session -----------------------------------------------------------------------
  // io: { write(Uint8Array): Promise, clearFrames(), waitFrame(ms): Promise<Uint8Array|null> }
  class DfuSession {
    constructor(io, opts = {}) {
      this.io = io;
      this.ackTimeoutMs = opts.ackTimeoutMs ?? 2000;
      this.maxAttempts = opts.maxAttempts ?? 3;
      this.sleep = opts.sleep ?? ((ms) => new Promise((r) => setTimeout(r, ms)));
      this.onProgress = opts.onProgress ?? (() => {});
      this.onLog = opts.onLog ?? (() => {});
      this.seq = 0;
      this.retries = 0;
    }

    static eraseWaitMs(size) { return Math.max(500, (Math.floor(size / FLASH_PAGE_SIZE) + 1) * FLASH_PAGE_ERASE_MS); }

    // Conservative: assumes a dual-bank bootloader that copies bank 1 -> bank 0 after STOP.
    static activateWaitMs(size) {
      return DfuSession.eraseWaitMs(size) + (Math.floor(size / FLASH_PAGE_SIZE) + 1) * FLASH_PAGE_WRITE_MS;
    }

    async send(payload, what) {
      this.seq = (this.seq + 1) % 8;
      const pkt = hciPacket(this.seq, payload);
      const want = (this.seq + 1) % 8;
      for (let attempt = 1; attempt <= this.maxAttempts; attempt++) {
        this.io.clearFrames();
        await this.io.write(pkt);
        const deadline = Date.now() + this.ackTimeoutMs;
        for (;;) {
          const left = deadline - Date.now();
          if (left <= 0) break;
          const frame = await this.io.waitFrame(left);
          if (!frame) break;
          const ack = parseAck(frame);
          if (ack === want) return;
          // ack === this.seq: the bootloader dropped our packet (bad CRC) -> resend at once
          if (ack === this.seq) break;
        }
        if (attempt < this.maxAttempts) {
          this.retries++;
          this.onLog('No acknowledgement for ' + what + ', resending (attempt ' + (attempt + 1) + ')');
        }
      }
      throw new DfuError('The board stopped answering during ' + what + '.',
        'Unplug and replug the board, double-tap RST to enter the bootloader, then flash again.');
    }

    async run(image, dat) {
      const size = image.length;
      this.onProgress({ stage: 'start', done: 0, total: size });
      this.onLog('Start: application, ' + size + ' bytes');
      await this.send([...u32le(DFU_START_PACKET), ...u32le(DFU_UPDATE_MODE_APP), ...u32le(0), ...u32le(0), ...u32le(size)], 'start');

      const erase = DfuSession.eraseWaitMs(size);
      this.onProgress({ stage: 'erase', done: 0, total: size, waitMs: erase });
      this.onLog('Erasing ' + Math.ceil(size / FLASH_PAGE_SIZE) + ' flash pages (' + Math.round(erase) + ' ms)');
      await this.sleep(erase);

      this.onLog('Init packet (' + dat.length + ' bytes, CRC16 ' + hex(rd16(dat, dat.length - 2)) + ')');
      await this.send([...u32le(DFU_INIT_PACKET), ...dat, ...u16le(0)], 'init packet');

      const packets = Math.ceil(size / DFU_PACKET_MAX_SIZE);
      for (let i = 0; i < packets; i++) {
        const chunk = image.subarray(i * DFU_PACKET_MAX_SIZE, (i + 1) * DFU_PACKET_MAX_SIZE);
        await this.send([...u32le(DFU_DATA_PACKET), ...chunk], 'data packet ' + (i + 1) + '/' + packets);
        this.onProgress({ stage: 'write', done: Math.min(size, (i + 1) * DFU_PACKET_MAX_SIZE), total: size });
        // Every 8 packets (one 4 KB flash page) the nRF52 stalls to write flash.
        if (i % 8 === 0) await this.sleep(FLASH_PAGE_WRITE_MS);
      }
      await this.sleep(FLASH_PAGE_WRITE_MS);

      this.onLog('Stop: bootloader verifies the CRC and activates the firmware');
      await this.send(u32le(DFU_STOP_DATA_PACKET), 'stop');
      this.onProgress({ stage: 'activate', done: size, total: size, waitMs: DfuSession.activateWaitMs(size) });
    }
  }

  const api = {
    ADAFRUIT_DEVICE_TYPE, SD_S140_6_1_1, SD_ANY, APP_START, APP_MAX_SIZE, UF2_FAMILY_NRF52840,
    DFU_PACKET_MAX_SIZE, DfuError, crc16, crc32, hciPacket, SlipDecoder, parseAck, headerChecksum,
    makeInitPacket, parseInitPacket, readZip, parseUf2, parseHex, checkApplication, loadFirmware,
    DfuSession, hex,
  };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.NrfDfu = api;
})(typeof globalThis !== 'undefined' ? globalThis : this);
