// SPDX-License-Identifier: MIT
// The agent's vector engine (MinimalBoot/Common/tdrive/tdrive_vec.c) on the register layer (tdrive_io.c), against a stand-in for the
// 6502 agent (Source/C64/TDriveAgent/tdagent.asm) here: the script ops, INSTALL and its fast-path vectors, chaining, the re-hook
// after RESTOR, a call that arrives while a ROM routine runs, and contexts left over by RUN/STOP+RESTORE. Then the same engine with
// the C128's 128-mode KERNAL against a model of its MMU: two RAM banks, the ROMs of the system bank, the common page at $0000-$03FF
// and the configuration register at $FF00. tdrive_vec_server.cpp serves the engine through tools/lib/pipe-server.mjs. Ported from
// teensyrom-tdrive's tests/test_vvec.py (whose VICE runs of the real agent stay there).
import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';

import { commandExists } from '../../../tools/lib/toolchain.mjs';
import { buildC, PipeServer } from '../../../tools/lib/pipe-server.mjs';

const SOURCE = path.join(import.meta.dirname, 'tdrive_vec_server.cpp');
const inCi = !['', '0', 'false'].includes(process.env.CI ?? '');
const missing = process.platform === 'win32' ? 'named pipes (not on Windows)' : ['c++', 'mkfifo'].find((t) => !commandExists(t));
const skip = missing && !inCi && `${missing} is not available`;
const opts = { skip, timeout: 120_000 };

const BASE = 0xde0a;
const C_VEC = 20;
const C_CONT = 21;
const OK = 0x5a;
const R_CMD = 0;
const E = { INSTALL: 0, OPEN: 1, CLOSE: 2, CHKIN: 3, CKOUT: 4, CLRCH: 5, BASIN: 6, BSOUT: 7, CLALL: 8, LOAD: 9, SAVE: 10, MAIN: 11 };
const RTS = BASE + 241;
const CTRAMP = BASE;
const ENTRIES = BASE + 12;
const F_BSOUT = BASE + 48;
const F_BASIN = BASE + 59;
const F_GETIN = BASE + 70;
const OLD = BASE + 6;
const STOCK = { 0x0302: 0xa483, 0x031a: 0xf34a, 0x031c: 0xf291, 0x031e: 0xf20e, 0x0320: 0xf250, 0x0322: 0xf333, 0x0324: 0xf157,
  0x0326: 0xf1ca, 0x032a: 0xf13e, 0x032c: 0xf32f, 0x0330: 0xf4a5, 0x0332: 0xf5ed };

const put16 = (arr, a, v) => { arr[a] = v & 0xff; arr[a + 1] = v >> 8; };
const bytes = (s) => Buffer.from(s, 'latin1');
const range = (n) => [...Array(n).keys()];

// The register layer and its engines; a test's setUp is reset()
class Drive {
  constructor() {
    assert.equal(missing, undefined, 'CI has c++ and mkfifo, so this test must not skip there');
    this.server = new PipeServer(buildC(SOURCE));
  }

  call(line) { return this.server.call(line); }
  reset() { this.call('reset'); }
  usb(present) { this.call(`usb ${present ? 1 : 0}`); }
  devices(d0, d1) { this.call(`devices ${d0} ${d1}`); }
  armScan() { return Number(this.call('armscan')); }
  engine(machine = 0) { return Number(this.call(`engine ${BASE} ${machine}`)); }
  win(data) { this.call(`win ${Buffer.from(data).toString('hex')}`); }
  send(engine, cmd) {
    const [polled, stat, window] = this.call(`send ${engine} ${cmd}`).split(' ');
    assert.equal(Number(polled), 1, 'the engine took the command');
    assert.equal(Number(stat), OK);
    return Buffer.from(window, 'hex');
  }
}

// runs the engine's scripts against a 64 KB memory image, as tdagent.asm does on the C64
class Agent {
  constructor(drive, engine) {
    this.drive = drive;
    this.engine = engine;
    this.mem = new Uint8Array(0x10000);
    for (const [k, v] of Object.entries(STOCK)) {
      const a = Number(k);
      put16(this.mem, a, v);
      if (a >= 0x0314) put16(this.mem, 0xfd30 + a - 0x0314, v);   // RESTOR's table
    }
    put16(this.mem, 0xe449, STOCK[0x0302]);   // INITV's ($E447 = $0300)
    this.mem.set([0x4c, 0x9e, 0xf4], 0xffd5); // the jump table's LOAD
    this.zp = { st: 0, nfiles: 0, dfltn: 0, dflto: 3 };
  }

  w16(a) { return this.mem[a] | (this.mem[a + 1] << 8); }
  rd(a, n) { return Buffer.from(this.mem.subarray(a, a + n)); }   // what the agent's PEEK / POKE see
  wr(a, d) { this.mem.set(d, a); }

  send(cmd) { return this.drive.send(this.engine, cmd); }

  frame(lo, { a = 0, x = 0, y = 0, p = 0x20 } = {}) {
    const z = this.zp;
    this.drive.win([y, x, a, p, lo & 0xff, z.st, z.nfiles, z.dfltn, z.dflto]);
    return this.run(this.send(C_VEC));
  }

  call(entry, regs) { return this.frame(ENTRIES + 3 * E[entry] + 2, regs); }
  result(regs) { return this.frame(CTRAMP + 5, regs); }

  // executes ops until a GO; returns [target, a, x, y, p]. A GO to ctramp is returned as is (the caller plays the routine)
  run(s) {
    let i = 0;
    for (;;) {
      const op = s[i++];
      if (op === 1) {                         // POKE lo hi n data (last byte first)
        const a = s[i] | (s[i + 1] << 8);
        const n = s[i + 2];
        this.wr(a, Buffer.from(s.subarray(i + 3, i + 3 + n)).reverse());
        i += 3 + n;
      } else if (op === 2) {                  // PEEK lo hi n -> window, C_CONT
        const a = s[i] | (s[i + 1] << 8);
        this.drive.win(this.rd(a, s[i + 2]));
        s = this.send(C_CONT);
        i = 0;
      } else if (op === 4) {                  // CONT
        s = this.send(C_CONT);
        i = 0;
      } else {
        assert.equal(op, 0, `script op ${op}`);
        const [y, p, a, x] = s.subarray(i, i + 4);
        return [s[126] | (s[127] << 8), a, x, y, p];
      }
    }
  }
}

let drive;
test.after(() => drive?.server.shutdown());
function c64() {
  drive ??= new Drive();
  drive.reset();
  return new Agent(drive, drive.engine());
}

function install(m) {
  const t = m.call('INSTALL', { a: 1, x: 2, y: 3 });
  assert.deepEqual(t.slice(0, 4), [RTS, 1, 2, 3]);
  assert.equal(t[4] & 1, 0, 'C clear');
}

test('INSTALL hooks the vectors and the fast paths', opts, () => {
  const m = c64();
  install(m);
  assert.equal(m.w16(0x031a), ENTRIES + 3 * E.OPEN);
  assert.equal(m.w16(0x0330), ENTRIES + 3 * E.LOAD);
  assert.equal(m.w16(0x0302), ENTRIES + 3 * E.MAIN);
  assert.equal(m.w16(0x0326), F_BSOUT);
  assert.equal(m.w16(0x0324), F_BASIN);
  assert.equal(m.w16(0x032a), F_GETIN);
  assert.deepEqual([m.w16(OLD), m.w16(OLD + 2), m.w16(OLD + 4)], [0xf1ca, 0xf157, 0xf13e], "the fast paths' old vectors");
  const before = m.rd(0x0300, 0x34);
  install(m);                                 // again: nothing changes, the old vectors stay the stock ones
  assert.ok(m.rd(0x0300, 0x34).equals(before));
  assert.equal(m.call('CLRCH')[0], 0xf333, 'CLRCHN with nothing of ours chains to the stock routine');
});

test('a launch INSTALL hooks only over the ROM\'s vectors', opts, () => {
  // the menu's PRG loader calls INSTALL with A = $A5: an autostart PRG that loaded over the vectors keeps its own
  const m = c64();
  put16(m.mem, 0x0326, 0x02a7);               // the PRG's own CHROUT vector
  const before = m.rd(0x0300, 0x34);
  let t = m.call('INSTALL', { a: 0xa5 });
  assert.deepEqual([t[0], t[4] & 1], [RTS, 1], 'refused, C set');
  assert.ok(m.rd(0x0300, 0x34).equals(before), 'nothing changed');
  put16(m.mem, 0x0326, 0xf1ca);
  put16(m.mem, 0x0302, 0x1234);               // IMAIN changed (a BASIC wedge in the PRG)
  t = m.call('INSTALL', { a: 0xa5 });
  assert.equal(t[4] & 1, 1);
  put16(m.mem, 0x0302, STOCK[0x0302]);
  t = m.call('INSTALL', { a: 0xa5 });
  assert.deepEqual([t[0], t[4] & 1], [RTS, 0], "the ROM's vectors: hooked");
  assert.equal(m.w16(0x0330), ENTRIES + 3 * E.LOAD);
});

test('INSTALL keeps a wedge as the old vector', opts, () => {
  const m = c64();
  put16(m.mem, 0x0330, 0xc123);               // a wedge installed before us
  install(m);
  m.mem[0xba] = 1;                            // the tape: not ours
  m.mem[0xb7] = 1;
  assert.equal(m.call('LOAD', { a: 0 })[0], 0xc123, 'chains to the wedge, not the ROM');
});

test('a chained call keeps its registers', opts, () => {
  const m = c64();
  install(m);
  m.mem[0xba] = 1;
  m.mem[0xb7] = 1;
  assert.deepEqual(m.call('LOAD', { a: 1, x: 0x34, y: 0x12, p: 0x21 }), [0xf4a5, 1, 0x34, 0x12, 0x21]);
});

test('MAIN hooks again after RESTOR, and only then', opts, () => {
  const m = c64();
  install(m);
  for (const [k, v] of Object.entries(STOCK)) if (Number(k) !== 0x0302) put16(m.mem, Number(k), v);   // RESTOR: $0302 stays ours
  assert.equal(m.call('MAIN')[0], 0xa483);
  assert.equal(m.w16(0x0330), ENTRIES + 3 * E.LOAD, 'hooked again');
  put16(m.mem, 0x0330, 0xc000);               // a wedge after us: left alone
  assert.equal(m.call('MAIN')[0], 0xa483);
  assert.equal(m.w16(0x0330), 0xc000);
});

test('a call during a ROM routine, then FILE NOT FOUND', opts, () => {
  // LOAD calls "SEARCHING FOR" (CALL); CLRCHN arrives meanwhile (nested); then the result; then FILE NOT FOUND
  const m = c64();
  install(m);
  m.wr(0x2000, bytes('NOPE'));
  Object.assign(m.mem, { [0xb7]: 4, [0xba]: 8, [0xbb]: 0x00, [0xbc]: 0x20, [0xb9]: 0 });
  let t = m.call('LOAD', { a: 0 });
  assert.equal(t[0], CTRAMP, 'a CALL');
  assert.equal(m.w16(CTRAMP + 1), 0xf5af, 'of SEARCHING FOR');
  assert.equal(m.call('CLRCH')[0], 0xf333, 'a call meanwhile is answered on its own');
  t = m.result();
  assert.equal(t[0], 0xf704, 'FILE NOT FOUND');
});

test('LOAD and SAVE round trip, and VERIFY', opts, () => {
  const m = c64();
  install(m);
  const data = Buffer.concat(Array(3).fill(Buffer.from(range(256))));
  m.wr(0x4000, data);
  m.wr(0x2000, bytes('BIN'));
  Object.assign(m.mem, { [0xb7]: 3, [0xba]: 8, [0xbb]: 0x00, [0xbc]: 0x20 });
  m.wr(0xc1, [0x00, 0x40]);
  put16(m.mem, 0xae, 0x4000 + data.length);
  let t = m.call('SAVE');
  assert.deepEqual([t[0], m.w16(CTRAMP + 1)], [CTRAMP, 0xf68f], 'SAVING');
  assert.equal(m.result()[0], RTS);
  m.mem.fill(0, 0x4000, 0x5000);
  m.mem[0xb9] = 1;                            // LOAD"BIN",8,1: the file's own address
  t = m.call('LOAD', { a: 0 });
  assert.equal(m.w16(CTRAMP + 1), 0xf5af);
  t = m.result();
  assert.deepEqual([t[0], m.w16(CTRAMP + 1)], [CTRAMP, 0xf5d2], 'LOADING');
  t = m.result();
  const end = 0x4000 + data.length;
  assert.deepEqual(t.slice(0, 4), [RTS, 0, end & 0xff, end >> 8], 'X/Y = the end address');
  assert.ok(m.rd(0x4000, data.length).equals(data));
  assert.equal(m.mem[0x90], 0x40);
  m.mem[0x4100] ^= 0xff;                      // VERIFY against a changed byte: ST bit 4, memory untouched
  m.call('LOAD', { a: 1 });
  m.result();
  m.result();
  assert.equal(m.mem[0x90] & 0x10, 0x10);
  assert.notEqual(m.mem[0x4100], data[0x100]);
});

test('contexts left over by RUN/STOP+RESTORE are dropped', opts, () => {
  // in the middle of a LOAD the engine waits for PEEK data that never comes; the next call starts afresh
  const m = c64();
  install(m);
  m.mem[0xb7] = 1;
  m.mem[0xba] = 8;
  m.drive.win([0, 0, 0, 0x20, (ENTRIES + 3 * E.LOAD + 2) & 0xff, 0, 0, 0, 3]);
  const s = m.send(C_VEC);
  assert.equal(s[0], 2, 'the LOAD asks for memory first (PEEK)');
  assert.equal(m.call('BASIN')[0], 0xf157, 'a new call is answered (keyboard: chained)');
  const t = m.run(m.send(C_CONT));            // a CONT nobody waits for: back to the caller, C set
  assert.deepEqual([t[0], t[1], t[4] & 1], [RTS, 5, 1]);
});

// ---- the C128 in 128 mode (teensyrom-tdrive docs/DESIGN.md 56) ----
const STOCK128 = { 0x0302: 0x4dc6, 0x031a: 0xefbd, 0x031c: 0xf188, 0x031e: 0xf106, 0x0320: 0xf14c, 0x0322: 0xf226, 0x0324: 0xef06,
  0x0326: 0xef79, 0x032a: 0xeeeb, 0x032c: 0xf222, 0x0330: 0xf26c, 0x0332: 0xf54e,
  0x0314: 0xfa65, 0x0316: 0xb003, 0x0318: 0xfa40, 0x0328: 0xf66e, 0x032e: 0xb006,   // (these five: RESTOR's, not hooked)
  0x0a00: 0x4003 };           // BASIC 7's warm start: the re-hook entry's vector (IMAIN is called with bank 14 in, no I/O)
const LAT128 = 0x0362;        // LAT, FAT $036C, SAT $0376
const ERR128 = (n) => 0xf67c + 3 * (n - 1);

// the agent on a C128 in 128 mode: what a PEEK / POKE reaches depends on the MMU's configuration register at $FF00
class Agent128 extends Agent {
  constructor(drive, engine) {
    super(drive, engine);
    this.ram = [new Uint8Array(0x10000), new Uint8Array(0x10000)];
    this.rom = new Uint8Array(0x10000).fill(0xea);   // BASIC 7 at $4000-$BFFF, editor and KERNAL at $C000-$FFFF
    this.ioPage = new Uint8Array(0x1000);
    this.cr = 0x00;                           // the system bank: ROMs and I/O in, RAM bank 0 below $4000
    this.mem = this.ram[0];                   // the zero page and the common page
    for (const [k, v] of Object.entries(STOCK128)) {
      const a = Number(k);
      put16(this.mem, a, v);
      if (a >= 0x0314 && a < 0x0334) put16(this.rom, 0xe073 + a - 0x0314, v);   // RESTOR's table
    }
    put16(this.rom, 0x4269, STOCK128[0x0302]);   // BASIC 7's init table ($4267 = $0300)
    this.rom.set([0x4c, 0x65, 0xf2], 0xffd5);    // the jump table's LOAD: JMP $F265
    this.switches = [];                       // every value written to $FF00
  }

  w16(a) { const b = this.rd(a, 2); return b[0] | (b[1] << 8); }

  // [array, index] that a CPU access at a reaches under the current configuration
  where(a, write) {
    const cr = this.cr;
    if (a < 0x0400) return [this.ram[0], a];  // the common page
    if (a >= 0xd000 && a < 0xe000 && !(cr & 1)) return [this.ioPage, a - 0xd000];
    let rom = a >= 0x4000 ? a < 0x8000 && !(cr & 0x02) : false;
    rom = rom || (a >= 0x8000 && a < 0xc000 && !(cr & 0x0c)) || (a >= 0xc000 && !(cr & 0x30));
    if (rom && !write) return [this.rom, a];  // a write to a ROM's area goes to the RAM below it
    return [this.ram[(cr >> 6) & 1], a];
  }

  rd(a, n) {
    return Buffer.from(range(n).map((k) => {
      if (a + k === 0xff00) return this.cr;
      const [arr, i] = this.where(a + k, false);
      return arr[i];
    }));
  }

  wr(a, d) {
    [...d].forEach((b, k) => {
      if (a + k === 0xff00) { this.cr = b; this.switches.push(b); return; }
      const [arr, i] = this.where(a + k, true);
      arr[i] = b;
    });
  }
}

function c128() {
  drive ??= new Drive();
  drive.reset();
  return new Agent128(drive, drive.engine(1));
}

// SETNAM + SETBNK as BASIC 7 does it: the name in bank `bank`
function name(m, text, bank = 1, at = 0xf000) {
  m.ram[bank].set(bytes(text), at);
  Object.assign(m.mem, { [0xb7]: text.length, [0xbb]: at & 0xff, [0xbc]: at >> 8, [0xc7]: bank });
}

test('C128: INSTALL and its vectors', opts, () => {
  const m = c128();
  assert.equal(m.call('MAIN')[0], 0x4003, "before INSTALL: BASIC 7's warm start");
  install(m);
  assert.equal(m.w16(0x0330), ENTRIES + 3 * E.LOAD);
  assert.equal(m.w16(0x0a00), ENTRIES + 3 * E.MAIN, 'the re-hook entry on $0A00');
  assert.equal(m.w16(0x0302), 0x4dc6, 'IMAIN left to BASIC 7');
  const before = Buffer.concat([m.rd(0x0300, 0x34), m.rd(0x0a00, 2)]);
  install(m);
  assert.ok(Buffer.concat([m.rd(0x0300, 0x34), m.rd(0x0a00, 2)]).equals(before), 'a second INSTALL changes nothing');
  assert.deepEqual([m.w16(OLD), m.w16(OLD + 2), m.w16(OLD + 4)], [0xef79, 0xef06, 0xeeeb], "the C128's CHROUT, CHRIN, GETIN");
  assert.equal(m.call('CLRCH')[0], 0xf226);
  assert.deepEqual(m.switches, [], "no bank switch for calls that read no memory of the caller's");
});

test('C128: INSTALL tells the machine by itself', opts, () => {
  // the firmware serves one agent for both modes: INSTALL reads the KERNAL's jump table and picks the profile
  drive ??= new Drive();
  drive.reset();
  const e = drive.engine();                   // a C64 engine, as after vvec_init alone
  const m = new Agent128(drive, e);
  assert.equal(m.call('MAIN')[0], 0xa483, "before INSTALL: the C64's numbers");
  const t = m.call('INSTALL', { a: 0xa5 });
  assert.deepEqual([t[0], t[4] & 1], [RTS, 0], "the C128's ROM tables matched");
  assert.deepEqual([m.w16(OLD), m.w16(OLD + 2)], [0xef79, 0xef06]);
  const back = new Agent(drive, e);           // GO64 / a reset into C64 mode: the same engine, back to the C64
  back.call('INSTALL', { a: 0xa5 });
  assert.equal(back.w16(OLD), 0xf1ca);
});

test('C128: a launch INSTALL checks the C128 ROMs\' tables', opts, () => {
  const m = c128();
  put16(m.mem, 0x0a00, 0x1300);               // the program's own warm start
  assert.equal(m.call('INSTALL', { a: 0xa5 })[4] & 1, 1, 'refused');
  put16(m.mem, 0x0a00, 0x4003);
  put16(m.mem, 0x0330, 0x1300);               // the program's own LOAD
  assert.equal(m.call('INSTALL', { a: 0xa5 })[4] & 1, 1, 'refused');
  put16(m.mem, 0x0330, STOCK128[0x0330]);
  const t = m.call('INSTALL', { a: 0xa5 });
  assert.deepEqual([t[0], t[4] & 1], [RTS, 0], "RESTOR's table ($E073) and BASIC 7's warm start: hooked");
  assert.equal(m.w16(0x031a), ENTRIES + 3 * E.OPEN);
});

test('C128: RESTOR, then the warm start hooks again', opts, () => {
  // RUN/STOP+RESTORE: the NMI routine runs RESTOR, then JMP ($0A00), which RESTOR leaves to us
  const m = c128();
  install(m);
  for (const [k, v] of Object.entries(STOCK128)) if (Number(k) >= 0x0314 && Number(k) < 0x0334) put16(m.mem, Number(k), v);
  assert.equal(m.call('MAIN')[0], 0x4003, "on to BASIC 7's warm start");
  assert.equal(m.w16(0x0330), ENTRIES + 3 * E.LOAD, 'hooked again');
  assert.equal(m.w16(0x0a00), ENTRIES + 3 * E.MAIN);
  assert.equal(m.w16(OLD), 0xef79, "the fast paths' old vectors: still the ROM's, not ours");
});

test('C128: SAVE, LOAD and VERIFY in bank 1', opts, () => {
  // name and data in bank 1 (BASIC 7 keeps strings there; BLOAD / BSAVE take a bank); bank 0 under them stays as it was
  const m = c128();
  install(m);
  const data = Buffer.from(range(700).map((i) => (i * 7) & 0xff));
  m.ram[1].set(data, 0x5000);
  m.ram[0].fill(0x11, 0x5000, 0x6000);
  name(m, 'DATA');
  m.mem[0xba] = 8;
  m.mem[0xc6] = 1;
  m.mem.set([0x00, 0x50], 0xc1);
  put16(m.mem, 0xae, 0x5000 + data.length);
  let t = m.call('SAVE');
  assert.deepEqual([t[0], m.w16(CTRAMP + 1)], [CTRAMP, 0xf5bc], "SAVING (the C128's)");
  assert.equal(m.result()[0], RTS);
  assert.equal(m.cr, 0x00, "the caller's configuration back");
  assert.ok(m.switches.includes(0x7e), 'bank 1 switched in (with I/O) to read it');
  m.ram[1].fill(0, 0x5000, 0x6000);
  m.mem[0xb9] = 1;
  t = m.call('LOAD', { a: 0 });
  assert.equal(m.w16(CTRAMP + 1), 0xf50f, "SEARCHING FOR (the C128's)");
  t = m.result();
  assert.equal(m.w16(CTRAMP + 1), 0xfc4a, "LOADING (the C128's, which copies $AE/$AF to $AC/$AD)");
  assert.equal(m.w16(0xae), 0x5000, '$AE/$AF = the start for it');
  t = m.result();
  const end = 0x5000 + data.length;
  assert.deepEqual(t.slice(0, 4), [RTS, 0, end & 0xff, end >> 8]);
  assert.ok(Buffer.from(m.ram[1].subarray(0x5000, end)).equals(data), 'loaded into bank 1');
  assert.ok(m.ram[0].subarray(0x5000, 0x6000).every((b) => b === 0x11), 'bank 0 untouched');
  assert.deepEqual([m.cr, m.mem[0x90]], [0x00, 0x40]);
  m.ram[1][0x5123] ^= 0xff;
  m.call('LOAD', { a: 1 });
  m.result();
  m.result();
  assert.equal(m.mem[0x90] & 0x10, 0x10, 'VERIFY ERROR in bank 1');
  assert.equal(m.cr, 0x00);
});

test('C128: SAVE from bank 0 under the ROMs', opts, () => {
  // bank 0 above $4000 is ROM in the system bank: the engine must read the RAM, not BASIC 7
  const m = c128();
  install(m);
  const data = Buffer.concat([Buffer.from(range(256)), Buffer.from(range(256))]);
  m.ram[0].set(data, 0x9000);
  name(m, 'LOW', 0, 0x1300);
  m.mem[0xba] = 8;
  m.mem[0xc6] = 0;
  m.mem.set([0x00, 0x90], 0xc1);
  m.mem.set([0x00, 0x92], 0xae);
  m.call('SAVE');
  m.result();
  m.ram[0].fill(0, 0x9000, 0x9200);
  m.mem[0xb9] = 1;
  m.call('LOAD', { a: 0 });
  m.result();
  m.result();
  assert.ok(Buffer.from(m.ram[0].subarray(0x9000, 0x9200)).equals(data));
  assert.equal(m.cr, 0x00);
});

test('C128: the caller\'s configuration is restored', opts, () => {
  // a program running with BASIC's ROMs switched out ($0E) gets $0E back, not the system bank
  const m = c128();
  install(m);
  m.cr = 0x0e;
  m.ram[1].set(range(16), 0x2000);
  name(m, 'CFG');
  m.mem[0xba] = 8;
  m.mem[0xc6] = 1;
  m.mem.set([0x00, 0x20], 0xc1);
  m.mem.set([0x10, 0x20], 0xae);
  m.call('SAVE');
  m.result();
  assert.equal(m.cr, 0x0e);
  assert.equal(m.switches.at(-1), 0x0e);
});

test('C128: the file table, and CLOSE with carry', opts, () => {
  // OPEN / CHKIN / CLOSE use the C128's file table at $0362; CLOSE with C set leaves channel 15 open on the drive (DCLOSE)
  const m = c128();
  install(m);
  name(m, 'I0', 0, 0x1300);
  Object.assign(m.mem, { [0xb8]: 15, [0xb9]: 15, [0xba]: 8 });
  let t = m.call('OPEN');
  assert.deepEqual([t[0], m.w16(CTRAMP + 1)], [CTRAMP, 0xefbd], 'the stock OPEN fills the table');
  Object.assign(m.mem, { [LAT128]: 15, [LAT128 + 10]: 8, [LAT128 + 20]: 0x6f });   // what it does
  m.zp.nfiles = 1;
  assert.equal(m.result()[0], RTS);
  t = m.call('CHKIN', { x: 15 });
  assert.deepEqual(t.slice(0, 2), [RTS, 8], 'A = the device');
  assert.deepEqual([m.mem[0x99], m.mem[0xba], m.mem[0xb9]], [8, 8, 0x6f]);
  t = m.call('CLOSE', { a: 15, p: 0x21 });
  assert.equal(t[0], 0xf188, 'chained');
  assert.equal(m.mem[LAT128 + 20], 0x6f, 'C set: the SA keeps bit 7 clear, as the stock routine sends nothing then');
  t = m.call('CLOSE', { a: 15, p: 0x20 });
  assert.equal(m.mem[LAT128 + 20], 0xef, 'C clear: closed on the drive, the stock routine only drops the entry');
});

// ---- the drives in BASIC 7's start-up message (teensyrom-tdrive docs/DESIGN.md 59) ----
// 40 columns: text as screen codes on the screen at $0400
function screenRow(m, text, row = 4, col = 11) {
  m.ram[0].set([...bytes(text)].map((c) => (c >= 0x40 && c < 0x60 ? c & 0x3f : c)), 0x0400 + 40 * row + col);
}

// the boot loader's INSTALL (A = $A5); plays PLOT, the editor's PRINT and LISTEN / SECOND / UNLSN.
// -> printed text by row, the PLOT calls, the LISTENed devices, the final GO
function launch(m, { cursor = [5, 0], mode = 0x00, listen } = {}) {
  Object.assign(m.mem, { [0xd7]: mode, [0xeb]: cursor[0], [0xec]: cursor[1] });
  const rows = {};
  const plots = [];
  const listened = [];
  let pos = null;
  let t = m.call('INSTALL', { a: 0xa5 });
  while (t[0] === CTRAMP) {
    const r = m.w16(CTRAMP + 1);
    const [, a, x, y] = t;
    m.zp.st = 0;
    if (r === 0xfff0) {
      assert.equal(t[4] & 1, 0, 'PLOT with C clear: set the cursor');
      plots.push([x, y]);
      pos = [x, y];
    } else if (r === 0xc00c) {
      (rows[pos[0]] ??= {})[pos[1]++] = String.fromCharCode(a);
    } else if (r === 0xffb1) {
      listened.push(a);
      if (!(listen && listen(a))) m.zp.st = 0x80;   // DEVICE NOT PRESENT
    } else assert.ok([0xff93, 0xffae].includes(r), 'SECOND / UNLSN');
    t = m.result();
  }
  m.zp.st = 0;
  const text = Object.fromEntries(Object.entries(rows).map(([k, v]) => [k, Object.keys(v).map(Number).sort((p, q) => p - q).map((c) => v[c]).join('')]));
  return { text, plots, listened, t };
}

test('C128: the drives on the 40-column start-up message', opts, () => {
  const m = c128();
  screenRow(m, 'ALL RIGHTS RESERVED');
  const { text, plots, listened, t } = launch(m);
  assert.deepEqual([t[0], t[4] & 1], [RTS, 0], 'hooked, C clear');
  assert.equal(m.w16(0x0330), ENTRIES + 3 * E.LOAD);
  assert.deepEqual(text, { 4: 'ALL RIGHTS RESERVED  TDRIVE SD 8 NOUSB' });
  assert.equal(text[4].length, 38);
  assert.deepEqual(plots, [[4, 1], [5, 0]], 'column 1 of row 4 (centered), then the cursor back where it was');
  assert.deepEqual(listened, [], 'fixed numbers: no scan');
});

test('C128: the drives on the 80-column start-up message', opts, () => {
  // the VDC's screen is not read: the cursor where the start-up message leaves it is the check
  const m = c128();
  drive.usb(true);
  drive.devices(8, 11);
  const { text, plots } = launch(m, { cursor: [6, 0], mode: 0x80 });
  assert.deepEqual(text, { 4: 'ALL RIGHTS RESERVED  TDRIVE SD 8 USB11' });
  assert.deepEqual(plots, [[4, 21], [6, 0]], 'column 21 of 80');
});

test('C128: no drives line anywhere else', opts, () => {
  let m = c128();
  let r = launch(m);                          // 40 columns, row 4 not the message (cleared, scrolled)
  assert.deepEqual([r.plots, r.t[0], r.t[4] & 1], [[], RTS, 0], 'hooked, nothing printed');
  m = c128();
  r = launch(m, { cursor: [12, 0], mode: 0x80 });   // 80 columns, the cursor moved on
  assert.deepEqual(r.plots, []);
  m = c128();
  screenRow(m, 'ALL RIGHTS RESERVED');
  m.mem[0xd7] = 0;
  install(m);                                 // SYS 56854: no A = $A5
  assert.equal(m.w16(0x0330), ENTRIES + 3 * E.LOAD);
  m = c128();
  screenRow(m, 'ALL RIGHTS RESERVED');
  put16(m.mem, 0x0330, 0x1300);               // the program's own LOAD: refused, nothing printed
  r = launch(m);
  assert.deepEqual([r.plots, r.t[4] & 1], [[], 1]);
  const c = new Agent(drive, drive.engine()); // a C64 (or C128 in C64 mode) launch: its banner is the KERNAL's
  c.mem.set([...bytes('ALL RIGHTS RESERVED')].map((b) => (b > 0x40 ? b & 0x3f : b)), 0x0400 + 171);
  assert.equal(c.call('INSTALL', { a: 0xa5 })[0], RTS, 'no PLOT');
});

test('C128: the drives line after the bus scan', opts, () => {
  // automatic numbers: the scan runs at the launch INSTALL, so the line shows what the drives keep; the first OPEN does not scan again
  const m = c128();
  drive.usb(true);
  drive.devices(0, 0);
  drive.armScan();
  screenRow(m, 'ALL RIGHTS RESERVED');
  const { text, listened } = launch(m, { listen: (d) => d === 8 });   // a real drive at 8
  assert.deepEqual(listened, [8, 9, 10]);
  assert.deepEqual(text, { 4: 'ALL RIGHTS RESERVED  TDRIVE SD 9 USB10' });
  assert.equal(m.mem[0x90], 0, 'ST as it was');
  name(m, 'X');
  m.mem[0xba] = 9;
  m.mem[0xb9] = 0;
  m.call('LOAD', { a: 0 });
  assert.equal(m.w16(CTRAMP + 1), 0xf50f, 'straight to SEARCHING FOR: no second scan');
});

test('C128: FILE NOT FOUND goes to the C128\'s error exit', opts, () => {
  const m = c128();
  install(m);
  name(m, 'NOPE');
  m.mem[0xba] = 8;
  m.mem[0xb9] = 0;
  m.call('LOAD', { a: 0 });
  assert.equal(m.result()[0], ERR128(4), 'FILE NOT FOUND');
  assert.equal(m.cr, 0x00);
});
