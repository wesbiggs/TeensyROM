// SPDX-License-Identifier: MIT
// The TDrive engine as the drive object of kernal-sim.mjs: Source/Teensy/tests/tdrive_bus_server.c built with the host's C compiler
// and spoken to over two named pipes, one request and one reply at a time, so the 6502 run stays synchronous. Each logical file maps
// to LISTEN / TALK on the engine's mailbox, as the KERNAL's serial routines do it. Used by tdcopy-run.test.mjs.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn, spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const SOURCE = path.join(root, 'Source/Teensy/tests/tdrive_bus_server.c');

let built;
function server() {
  if (built) return built;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'tdrive-bus-'));
  const exe = path.join(dir, 'tdrive_bus_server');
  const r = spawnSync('cc', ['-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-o', exe, SOURCE], { encoding: 'utf8' });
  if (r.status !== 0) throw new Error(r.stderr);
  return (built = exe);
}

const hex = (s) => (s.length ? Buffer.from(s, 'latin1').toString('hex') : '-');

export class TDriveBus {
  // card: the folder behind unit 1 (the SD card)
  constructor(card) {
    this.dir = fs.mkdtempSync(path.join(os.tmpdir(), 'tdrive-bus-'));
    const req = path.join(this.dir, 'req');
    const rsp = path.join(this.dir, 'rsp');
    for (const f of [req, rsp]) {
      const r = spawnSync('mkfifo', [f]);
      if (r.status !== 0) throw new Error(`mkfifo ${f} failed`);
    }
    this.child = spawn(server(), [req, rsp, card], { stdio: ['ignore', 'ignore', 'inherit'] });
    this.out = fs.openSync(req, 'w');          // both sides open in the same order, so neither waits for good
    this.in = fs.openSync(rsp, 'r');
    this.pending = '';
    this.files = new Map();
    this.st = 0;
    this.units = new Map();
  }

  call(line) {
    fs.writeSync(this.out, line + '\n');
    const buf = Buffer.alloc(1 << 16);
    for (;;) {
      const nl = this.pending.indexOf('\n');
      if (nl >= 0) {
        const reply = this.pending.slice(0, nl);
        this.pending = this.pending.slice(nl + 1);
        if (reply === 'error') throw new Error(`tdrive_bus_server: ${line.slice(0, 80)} failed`);
        return reply;
      }
      const n = fs.readSync(this.in, buf, 0, buf.length, null);
      if (n === 0) throw new Error('tdrive_bus_server ended');
      this.pending += buf.toString('latin1', 0, n);
    }
  }

  shutdown() {
    try { fs.writeSync(this.out, 'quit\n'); } catch { /* already gone */ }
    fs.closeSync(this.out);
    fs.closeSync(this.in);
    fs.rmSync(this.dir, { recursive: true, force: true });
  }

  // ---- the engine, as a test sets it up and checks it ----
  devices(d0, d1) { this.call(`devices ${d0} ${d1}`); }
  attach(unit, file) { this.call(`attach ${unit} ${file ?? '-'}`); }
  colours(text) { this.call(`colours ${text ?? '-'}`); }
  listen(dev, sa, bytes = '') { return Number(this.call(`listen ${dev} ${sa} ${hex(bytes)}`)); }
  talk(dev, sa) {
    const [data, st] = this.call(`talk ${dev} ${sa}`).split(' ');
    return [data === '-' ? Buffer.alloc(0) : Buffer.from(data, 'hex'), Number(st)];
  }
  status(dev) { return this.talk(dev, 0x6f)[0].toString('latin1').replace(/\r$/, ''); }
  dumpUnit(unit) { return this.dump(`dumpunit ${unit}`); }
  dumpCard(name) { return this.dump(`dumpcard ${name}`); }
  dump(req) {
    const f = path.join(this.dir, 'dump');
    this.call(`${req} ${f}`);
    return fs.readFileSync(f);
  }
  readFile(unit, name) {
    const r = this.call(`readfile ${unit} ${name}`);
    return r === 'none' ? null : r === '-' ? Buffer.alloc(0) : Buffer.from(r, 'hex');
  }
  // a blank image of size bytes (174848: d64, 349696: d71) holding these PRG files ([name, Buffer]); names in PETSCII capitals
  makeImage(file, size, name, id, files = []) {
    const list = files.map(([n, data]) => ` ${n} ${data.length ? data.toString('hex') : '-'}`).join('');
    this.call(`mkimg ${file} ${size} ${name.replaceAll(' ', '_')} ${id}${list}`);
    return fs.readFileSync(file);
  }

  // ---- what kernal-sim.mjs calls ----
  open(lf, dev, sa, name) {
    this.files.set(lf, [dev, sa]);
    this.listen(dev, 0xf0 | sa, name);
  }

  close(lf) {
    const [dev, sa] = this.files.get(lf);
    this.files.delete(lf);
    this.listen(dev, 0xe0 | sa);
  }

  put(lf, text) {
    const [dev, sa] = this.files.get(lf);
    this.listen(dev, 0x60 | sa, text);
  }

  getline(lf) { return this.status(this.files.get(lf)[0]); }

  get(lf) {
    const [dev, sa] = this.files.get(lf);
    const [b, st] = this.call(`get ${dev} ${0x60 | sa}`).split(' ').map(Number);
    this.st = st;
    return b < 0 ? 13 : b;
  }
}
