// SPDX-License-Identifier: MIT
// The TDrive engine as the drive object of kernal-sim.mjs: Source/Teensy/tests/tdrive_bus_server.c built with the host's C compiler
// and spoken to through pipe-server.mjs, one request and one reply at a time, so the 6502 run stays synchronous. Each logical file maps
// to LISTEN / TALK on the engine's mailbox, as the KERNAL's serial routines do it. Used by tdcopy-run.test.mjs.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildC, PipeServer } from '../lib/pipe-server.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const SOURCE = path.join(root, 'Source/Teensy/tests/tdrive_bus_server.c');

const hex = (s) => (s.length ? Buffer.from(s, 'latin1').toString('hex') : '-');

export class TDriveBus {
  // card: the folder behind unit 1 (the SD card)
  constructor(card) {
    this.server = new PipeServer(buildC(SOURCE), [card]);
    this.dir = fs.mkdtempSync(path.join(path.dirname(this.server.dir), 'tdrive-bus-'));
    this.files = new Map();
    this.st = 0;
    this.units = new Map();
  }

  call(line) { return this.server.call(line); }

  shutdown() {
    this.server.shutdown();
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
