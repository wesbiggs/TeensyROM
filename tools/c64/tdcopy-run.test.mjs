// SPDX-License-Identifier: MIT
// TDrive Copy Utility (Source/C64/TDriveCopy/tdcopy.asm, from its committed header) run on the host 6502, with kernal-sim.mjs
// answering its KERNAL calls and the real TDrive engine (tdrive-bus.mjs) on both units: unit 8 plays the real floppy drive (the
// program only knows the TDrive units from its device registers, and those say 9), unit 9 is the SD card with a folder behind it (CD:
// mounts, N:NAME.D64 creates, "!STATE" gives the TR menu's colours). A real 1541's side of the sector copy (U1 / U2 / B-P on a true
// drive) is tested in teensyrom-tdrive's VICE runs; this tests the program's logic, its screens and the bytes it moves. Ported from
// teensyrom-tdrive's tests/test_tdcopy.py.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { commandExists } from '../lib/toolchain.mjs';
import { loadPrg } from './settings-sim.mjs';
import { C64 } from './kernal-sim.mjs';
import { TDriveBus } from './tdrive-bus.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const PRG = loadPrg(path.join(root, 'Source/Teensy/TRMenuFiles/ROMs/tdcopy.prg.h'));

const D64 = 174848;
const D71 = 349696;
const SD = 9;
const FLOPPY = 8;
const BAD_FREE = [30, 5];                     // a free sector the error table marks 21 (READ ERROR, byte 3)
const HELLO = Buffer.concat([Buffer.from([1, 8]), ...Array(3).fill(Buffer.from([...Array(256).keys()]))]);

const inCi = !['', '0', 'false'].includes(process.env.CI ?? '');
const missing = process.platform === 'win32' ? 'named pipes (not on Windows)' : ['cc', 'mkfifo'].find((t) => !commandExists(t));
const skip = missing && !inCi && `${missing} is not available`;
const opts = { skip, timeout: 300_000 };

// the byte offset of track t, sector s in a 35-track image
const off = (t, s) => {
  let n = s;
  for (let x = 1; x < t; x++) n += x <= 17 ? 21 : x <= 24 ? 19 : x <= 30 ? 18 : 17;
  return n * 256;
};

// One test's machine: the card, the floppy and the engine behind them
class Rig {
  constructor() {
    assert.equal(missing, undefined, 'CI has cc and mkfifo, so this test must not skip there');
    this.tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'tdcopy-'));
    this.card = path.join(this.tmp, 'card');
    fs.mkdirSync(this.card);
    this.vd = new TDriveBus(this.card);
    this.game = this.vd.makeImage(path.join(this.card, 'game.d64'), D64, 'GAME DISK', 'G1', [['HELLO', HELLO], ['MORE', Buffer.alloc(5000)]]);
    this.vd.makeImage(path.join(this.tmp, 'floppy.d64'), D64, 'OLD FLOPPY', 'F1', [['OLD', Buffer.alloc(300)]]);
    this.vd.devices(FLOPPY, SD);
    this.vd.attach(0, path.join(this.tmp, 'floppy.d64'));
    this.vd.attach(1, null);
    this.vd.units = new Map([[FLOPPY, {}], [SD, {}]]);
  }

  done() {
    this.vd.shutdown();
    fs.rmSync(this.tmp, { recursive: true, force: true });
  }

  start(keys = [], { mem = {}, ...kw } = {}) {
    this.b = new C64(PRG, this.vd, { mem: { 56854: SD, 56855: 0, ...mem }, ...kw });
    this.b.press(...keys);
    return this.b.run(60_000_000);
  }

  keys(...k) {
    this.b.press(...k);
    return this.b.run(60_000_000);
  }

  row(r) { return this.b.screen.row(r); }
  text() { return this.b.screen.text(); }
  cell(t, s) { return [this.b.mem[0x0400 + (4 + s) * 40 + 3 + t], this.b.mem[0xd800 + (4 + s) * 40 + 3 + t]]; }
  floppy() { return this.vd.dumpUnit(0); }
  sd(name) { return this.vd.dumpCard(name); }   // an image on the card as the drive sees it (a mounted one as it is in memory)

  // the agent's SD unit has the provisional number 8 until a scan; kernal-sim renumbers it on VIO_SCAN / VIO_FREE
  agent(real) {
    this.vd.units = new Map([[8, { title: 'SD' }]]);
    const r = this.start([], { mem: { 56854: 8 }, layout: 'agent', real, realOpen: true });
    assert.ok(this.b.ioWrites.every((a) => a >= 0xdf40), "nothing written to IO1 (the agent's code)");
    return r;
  }
}

function rigTest(name, fn) {
  test(name, opts, () => {
    const t = new Rig();
    try { fn(t); } finally { t.done(); }
  });
}

rigTest('menu', (t) => {
  assert.equal(t.start(), 'key');
  assert.ok(t.row(0).includes('TDCOPY'));
  assert.ok(t.text().includes('TDRIVE: SD UNIT 9'));
  assert.ok(t.text().includes(' F  COPY FILES'));
  assert.ok(t.text().includes(' D  COPY A WHOLE DISK, SECTOR BY SECTOR'));
  assert.equal(t.keys('Q'), 'end');
});

rigTest('the TR menu\'s colours: defaults, then from "!STATE"', (t) => {
  t.start();
  assert.deepEqual([t.b.mem[53280], t.b.mem[53281]], [4, 0]);
  assert.deepEqual([...new Set([...Array(39).keys()].map((c) => t.b.screen.col[0][c]))], [4]);
  assert.ok([...Array(39).keys()].every((c) => t.b.screen.rev[0][c]));
  assert.deepEqual([t.b.mem[0x0427], t.b.mem[0xd827]], [0xa0, 4], "the banner's last column");
  t.vd.colours('6E1F3C5');                    // background 6, border 14, banner 1, time 15, option 3, sources 12, name 5
  t.start([], { mem: { 53280: 2, 53281: 11, 0x0286: 1 } });
  assert.deepEqual([t.b.mem[53280], t.b.mem[53281]], [14, 6]);
  const r = [...Array(25).keys()].find((i) => t.row(i).includes('COPY FILES'));
  const c = t.row(r).indexOf('F');
  assert.deepEqual([t.b.screen.col[r][c], t.b.screen.rev[r][c]], [3, true]);   // a key: reverse, option colour
  assert.equal(t.b.screen.col[r][t.row(r).indexOf('COPY')], 12);               // what it does: sources colour
  assert.equal(t.keys('Q'), 'end');
  assert.deepEqual([t.b.mem[53280], t.b.mem[53281], t.b.mem[0x0286]], [2, 11, 1], 'Q gives back the colours found at the start');
});

rigTest('an image onto the floppy, formatted first', (t) => {
  assert.equal(t.start(['D', '9\r', '8\r', 'GAME.D64\r']), 'key');
  assert.ok(t.text().includes('DISK "GAME DISK" ID G1'), t.text());
  assert.ok(t.text().includes('THE DISK IN UNIT 8 WILL BE OVERWRITTEN.'));
  assert.equal(t.keys('F'), 'key');
  assert.ok(t.row(1).includes('DONE, 0 READ ERRORS'), t.row(1));
  assert.ok(t.row(0).includes('PRESS A KEY'));
  assert.ok(t.floppy().equals(t.game), 'the floppy is the image, byte for byte');
  assert.deepEqual(t.cell(1, 0), [0x51, 13]);   // done: a ball in the name colour
  assert.equal(t.cell(35, 16)[0], 0x51);
  assert.ok(![0x51, 0x2e].includes(t.cell(35, 17)[0]), 'track 35 has 17 sectors');
  assert.equal(t.cell(18, 18)[0], 0x51);
  assert.ok(![0x51, 0x2e].includes(t.cell(18, 19)[0]));
  assert.equal(t.vd.status(FLOPPY).slice(0, 2), '00');
  assert.equal(t.keys(' '), 'key');
  assert.ok(t.text().includes('COPY FILES'), 'back in the menu');
});

rigTest('the floppy into a new image', (t) => {
  const want = t.floppy();
  assert.equal(t.start(['D', '8\r', '9\r', 'GAME\r']), 'key');
  assert.ok(t.text().includes('ERROR 63,FILE EXISTS'), 'GAME.D64 is there: the N: error is shown, nothing is written');
  assert.ok(fs.readFileSync(path.join(t.card, 'game.d64')).equals(t.game));
  t.keys(' ');
  assert.equal(t.keys('D', '8\r', '9\r', 'COPY\r'), 'key');
  assert.ok(t.row(1).includes('DONE, 0 READ ERRORS'), t.row(1));
  assert.ok(fs.existsSync(path.join(t.card, 'copy.d64')), '.D64 added to the name');
  assert.ok(t.sd('copy.d64').equals(want));
});

rigTest('writing over the mounted image', (t) => {
  t.vd.listen(SD, 0x6f, 'CD:GAME.D64');
  const want = t.floppy();
  assert.equal(t.start(['D', '8\r', '9\r', '\r']), 'key');
  assert.ok(t.text().includes('WRITE OVER THE IMAGE ON UNIT 9 (Y/N)?'));
  t.keys('N');
  assert.ok(t.text().includes('COPY FILES'), 'N: back to the menu');
  assert.ok(t.sd('game.d64').equals(t.game));
  t.keys('D', '8\r', '9\r', '\r', 'Y');
  assert.ok(t.row(1).includes('DONE'), t.row(1));
  assert.ok(t.sd('game.d64').equals(want));
});

rigTest('read errors are counted and the data copied', (t) => {
  // BADFILE (1000 bytes) whose second sector the error table marks 23 (byte 5), and BAD_FREE marked 21 (byte 3)
  const file = path.join(t.card, 'bad.d64');
  const img = t.vd.makeImage(file, D64, 'TDBAD', 'BD', [['BADFILE', Buffer.from([0x00, 0xc0, ...Array.from({ length: 998 }, (_, j) => 1 + (j % 250))])]]);
  const e = off(18, 1) + 2;                   // the first directory entry
  let [bt, bs] = [img[e + 1], img[e + 2]];
  [bt, bs] = [img[off(bt, bs)], img[off(bt, bs) + 1]];
  const errs = Buffer.alloc(683, 1);
  errs[off(bt, bs) / 256] = 5;
  errs[off(...BAD_FREE) / 256] = 3;
  fs.writeFileSync(file, Buffer.concat([img, errs]));
  assert.equal(t.start(['D', '9\r', '8\r', 'BAD.D64\r', 'W']), 'key');
  assert.ok(t.row(1).includes('DONE, 2 READ ERRORS'), t.row(1));
  assert.ok(t.floppy().equals(img), "the sectors' data copied as the drive gave it");
  assert.deepEqual(t.cell(bt, bs), [0xb3, 10], 'error 23: a reverse 3 in the time colour');
  assert.deepEqual(t.cell(...BAD_FREE), [0xb1, 10]);
});

rigTest('a write-protected destination stops the copy', (t) => {
  t.vd.listen(FLOPPY, 0x6f, 'W-1');
  assert.equal(t.start(['D', '9\r', '8\r', 'GAME.D64\r', 'W']), 'key');
  assert.ok(t.row(1).includes('26,WRITE PROTECT ON AT 1/0'), t.row(1));
  assert.equal(t.cell(1, 0)[0], 0x2b, 'the sector being copied');
  assert.equal(t.cell(1, 1)[0], 0x2e);
});

rigTest('no image mounted', (t) => {
  assert.equal(t.start(['D', '9\r', '8\r', '\r']), 'key');
  assert.ok(t.text().includes('ERROR 74,DRIVE NOT READY'));
});

rigTest('not a 1541 disk', (t) => {
  t.vd.makeImage(path.join(t.card, 'two.d71'), D71, 'TWO', '22');
  assert.equal(t.start(['D', '9\r', '8\r', 'TWO.D71\r']), 'key');
  assert.ok(t.text().includes('DOES NOT LOOK LIKE A 1541 DISK'));
  t.keys('N');
  assert.ok(t.text().includes('COPY FILES'));
});

rigTest('cancel before writing a real destination', (t) => {
  const want = t.floppy();
  t.start(['D', '9\r', '8\r', 'GAME.D64\r', 'Q']);
  assert.ok(t.text().includes('COPY FILES'));
  assert.ok(t.floppy().equals(want));
});

rigTest('copying files', (t) => {
  t.vd.listen(SD, 0x6f, 'CD:GAME.D64');
  assert.equal(t.start(['F', '9\r', '8\r']), 'key');
  assert.ok(t.text().includes('"HELLO"'));
  t.keys('A\r', 'N');
  assert.ok(t.text().includes('2 COPIED, 0 SKIPPED, 0 FAILED'), t.text());
  assert.ok(t.vd.readFile(0, 'HELLO').equals(HELLO));
  t.keys('\r');
  assert.ok(t.text().includes('COPY FILES'), 'RETURN at the prompt: back to the menu');
});

// ---- the TDrive agent: registers at $DF40, IO1 $DE0A-$DEFF is its code ----
rigTest('agent, with a real drive at 8', (t) => {
  assert.equal(t.agent([8]), 'key');
  assert.deepEqual(t.b.scans, [14, 15], 'VIO_SCAN, then VIO_FREE at 9 (8 answered)');
  assert.deepEqual([...t.vd.units.keys()], [9]);
  assert.ok(t.text().includes('TDRIVE: SD UNIT 9'));
  assert.equal(t.keys('D', '9\r', '8\r', 'GAME.D64\r', 'W'), 'key');
  assert.ok(t.row(1).includes('DONE, 0 READ ERRORS'), t.row(1));
  assert.ok(t.floppy().equals(t.game), 'the SD image onto the real drive at 8');
});

rigTest('agent, with an empty bus', (t) => {
  assert.equal(t.agent([]), 'key');
  assert.deepEqual(t.b.scans, [14, 15], 'VIO_FREE at 8: nobody there');
  assert.ok(t.text().includes('TDRIVE: SD UNIT 8'));
});

rigTest('no TDrive handler: no TDrive unit, whatever DEV0 reads, and nothing written to IO', (t) => {
  assert.equal(t.start([], { layout: null }), 'key');
  assert.ok(!t.text().includes('SD UNIT'));
  assert.deepEqual(t.b.ioWrites, []);
  assert.equal(t.keys('Q'), 'end');
});

rigTest('Multi IO without TDrive in its set (SwiftLink + REU): no TDrive unit, nothing written to IO', (t) => {
  assert.equal(t.start([], { layout: null, desc: [0x54, 0x52, 0x06, 0, 0x20, 0] }), 'key');
  assert.ok(!t.text().includes('SD UNIT'));
  assert.deepEqual(t.b.ioWrites, []);
});
