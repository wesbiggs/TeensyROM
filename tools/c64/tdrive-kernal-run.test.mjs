// SPDX-License-Identifier: MIT
// Runs the TDrive KERNAL patch from its committed table (build-tdrive-kernal.test.mjs keeps that table in step with
// Source/C64/TDriveKernal) on the in-repo 6502. No Commodore ROM: only the patch's own bytes are in the image, and the stock
// routines it calls are played here by address (the serial bus at $ED11 / $ED36 / $EE97 / $EEA9, BASIC's STROUT, CHROUT).
// Running into any other KERNAL address is a failure. Ported from teensyrom-tdrive's py65 tests (test_reset_hook.py,
// test_vcall_gate.py, test_bus_scan.py, test_banner.py).
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Mos6502, FLAG } from '../lib/mos6502.mjs';
import { headerRuns, KERNAL_HEADER } from '../build-tdrive-kernal.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const RUNS = headerRuns(fs.readFileSync(path.join(root, KERNAL_HEADER), 'utf8'));

// the mailbox (tdrive/tdrive_io.h) at IO1 $DE0A and Multi IO's descriptor at IO2 $DF38
const CMD = 0xde0a;
const ARG = 0xde0b;
const DATA = 0xde0c;
const STAT = 0xde0d;
const MST = 0xde0e;
const LEN = 0xde0f;
const ID0 = 0xdf38;
const ID1 = 0xdf39;
const WIN = 0xdf80;
const OK = 0x5a;
const NOTMINE = 0xa5;
const SCAN = 0x3c;
const BUSY = 0x80;
const C_LISTEN = 1;
const C_SECOND = 3;
const C_UNLSN = 7;
const C_SCAN = 14;
const C_FREE = 15;
const C_MENU = 16;
const ST = 0x90;
const RET = 0x1234;                           // the caller of a hooked entry: a JSR from $1231
const HERE = { [ID0]: 0x54, [ID1]: 0x52 };    // Multi IO answers: "TR"
const unanswered = (a) => a >> 8;             // an IO address nobody answers: the bus floats to its high byte

const inPatch = (pc) => RUNS.some((r) => pc >= r.addr && pc < r.addr + r.data.length);
const tagRun = RUNS.find((r) => Buffer.from(r.data).includes('TDUNITS:'));

function kernal(units) {
  const rom = new Uint8Array(0x2000);
  for (const { addr, data } of RUNS) rom.set(data, addr - 0xe000);
  if (units) {
    const at = tagRun.addr - 0xe000 + Buffer.from(tagRun.data).indexOf('TDUNITS:') + 8;
    rom[at] = units[0];
    rom[at + 1] = units[1];
  }
  return rom;
}

// A C64 with the patched KERNAL; io(read)/io(write) answer IO1 and IO2
function machine(io, units) {
  const ram = new Uint8Array(0x10000);
  const rom = kernal(units);
  const cpu = new Mos6502({
    read: (a) => (a >= 0xe000 ? rom[a - 0xe000] : a >= 0xde00 ? io.read(a) : ram[a]),
    write: (a, v) => {
      if (a >= 0xde00 && a < 0xe000) io.write(a, v);
      else ram[a] = v;
    },
  });
  return { cpu, ram };
}

const rts = (cpu) => {
  const lo = cpu.read(0x100 | ((cpu.s + 1) & 0xff));
  const hi = cpu.read(0x100 | ((cpu.s + 2) & 0xff));
  cpu.s = (cpu.s + 2) & 0xff;
  cpu.pc = ((lo | (hi << 8)) + 1) & 0xffff;
};

// Steps until stop(pc) gives a result; traps[pc] plays a stock routine instead of stepping. Anything else above $E000 that is not
// the patch's own code is a failure.
function drive(cpu, { traps = {}, stop, limit = 5_000_000 }) {
  for (let i = 0; i < limit; i++) {
    const pc = cpu.pc;
    const done = stop(pc);
    if (done !== undefined) return done;
    if (traps[pc]) traps[pc](cpu);
    else {
      assert.ok(pc < 0xe000 || inPatch(pc), `ran into stock code at $${pc.toString(16)}`);
      cpu.step();
    }
  }
  throw new Error(`still running at $${cpu.pc.toString(16)}`);
}

// IO answered from a script: regs maps an address to a value or a list (one per read, the last one sticks); answer is the STAT token
// once a command is written (null: STAT stays BUSY). Writes are recorded; the window reads back what was written to it.
function scripted(regs, answer = OK) {
  const io = { writes: [], cmd: false, win: {}, regs: Object.fromEntries(Object.entries(regs).map(([a, v]) => [a, Array.isArray(v) ? [...v] : v])) };
  io.read = (a) => {
    if (a === STAT && io.cmd) return answer ?? BUSY;
    if ((a === DATA || a === MST) && io.cmd) return 0;
    if (a in io.win) return io.win[a];
    if (a in io.regs) {
      const v = io.regs[a];
      return Array.isArray(v) ? (v.length > 1 ? v.shift() : v[0]) : v;
    }
    return unanswered(a);
  };
  io.write = (a, v) => {
    io.writes.push([a, v]);
    if (a === CMD) io.cmd = true;
    if (a >= WIN) io.win[a] = v;
  };
  return io;
}

const callFrom = (cpu, ram) => {
  cpu.s = 0xfd;
  ram[0x1ff] = (RET - 1) >> 8;
  ram[0x1fe] = (RET - 1) & 0xff;
};

// ---- the cold-start hook: $FCE2 (the RESET vector, also SYS64738) asks for the TR menu only when "TR" reads at $DF38 ----

function reset(regs, answer = OK) {
  const io = scripted(regs, answer);
  const { cpu } = machine(io);
  cpu.pc = 0xfce2;
  cpu.s = 0;
  cpu.p |= FLAG.D;                            // undefined at power-on: the stock path does CLD itself
  let spin = 0;
  return drive(cpu, {
    stop: (pc) => {
      if (pc === 0xfce5) return { what: 'stock', writes: io.writes, s: cpu.s };
      spin = cpu.lastPc === pc ? spin + 1 : 0;
      cpu.lastPc = pc;
      if (spin > 50) return { what: 'spin', writes: io.writes, s: cpu.s };   // BCC *: waiting for the Teensy's reset into the menu
      return undefined;
    },
  });
}

const SENT = [[ARG, 0], [CMD, C_MENU]];       // vcall writes ARG ($A7: 0 here; VIO_MENU ignores it), then CMD

test('reset hook: with Multi IO answering, VIO_MENU goes out and the CPU waits for the reset into the menu', () => {
  assert.deepEqual(reset(HERE), { what: 'spin', writes: SENT, s: reset(HERE).s });
});

test('reset hook: under the TR menu\'s handler or with no TR, nothing is written and the stock cold start goes on', () => {
  for (const regs of [{}, Object.fromEntries([...Array(11)].map((_, i) => [CMD + i, 0x54])), { 0xde19: 0xd6, 0xde1a: 0x64 }]) {
    const r = reset(regs);
    assert.deepEqual([r.what, r.writes, r.s], ['stock', [], 0xff], JSON.stringify(regs));
  }
});

test('reset hook: a late (bit-mixed) descriptor read sends nothing', () => {
  assert.deepEqual(reset({ [ID0]: [0x54, 0x50], [ID1]: 0x52 }).writes, []);
  assert.deepEqual(reset({ [ID0]: 0x54, [ID1]: 0x53 }).writes, []);
});

test('reset hook: "TR" but the Teensy never answers, or says not mine: the stock cold start after all', () => {
  const silent = reset(HERE, null);
  assert.deepEqual([silent.what, silent.writes, silent.s], ['stock', SENT, 0xff]);
  const notMine = reset(HERE, NOTMINE);
  assert.deepEqual([notMine.what, notMine.writes], ['stock', SENT]);
});

// ---- the mailbox gate (td_here, asked by vcall): no handler, no mailbox writes, the real bus at once ----

function listen(regs, answer = OK) {
  const io = scripted(regs, answer);
  const { cpu, ram } = machine(io);
  callFrom(cpu, ram);
  Object.assign(cpu, { a: 8, x: 0x33, y: 0x44, pc: 0xed0c });
  return drive(cpu, {
    stop: (pc) => (pc === RET ? 'mailbox' : pc === 0xf0a4 ? 'bus' : undefined),
  }) && { what: cpu.pc === RET ? 'mailbox' : 'bus', writes: io.writes, steps: cpu.steps, x: cpu.x, y: cpu.y };
}

const sent = (writes, cmd) => writes.some(([a, v]) => a === CMD && (cmd === undefined || v === cmd));

test('gate: with the handler, LISTEN 8 goes through the mailbox and keeps X and Y; "not mine" goes to the real bus', () => {
  const r = listen(HERE);
  assert.equal(r.what, 'mailbox');
  assert.ok(sent(r.writes, C_LISTEN) && r.writes.some(([a, v]) => a === ARG && v === 8));
  assert.deepEqual([r.x, r.y], [0x33, 0x44]);
  const notMine = listen(HERE, NOTMINE);
  assert.ok(notMine.what === 'bus' && sent(notMine.writes, C_LISTEN));
});

test('gate: no handler, or the TR menu\'s own: the real bus at once, nothing written, no time-out', () => {
  const r = listen({});
  assert.deepEqual([r.what, r.writes, r.x, r.y], ['bus', [], 0x33, 0x44]);
  assert.ok(r.steps < 60, `${r.steps} steps`);
  for (const ids of [{}, { 0xde19: 0xd6, 0xde1a: 0x64 }]) {
    for (const stat of [OK, NOTMINE, SCAN, 0]) {
      const m = listen({ ...ids, [STAT]: stat });
      assert.ok(m.what === 'bus' && m.writes.length === 0 && m.steps < 60, JSON.stringify({ ids, stat, m }));
    }
  }
});

test('gate: up to 3 late descriptor reads still reach the mailbox, a 4th miss in a row goes to the bus', () => {
  for (const misses of [1, 2, 3]) {
    const r = listen({ [ID0]: [...Array(misses).fill(0x50), 0x54], [ID1]: 0x52 });
    assert.ok(r.what === 'mailbox' && sent(r.writes, C_LISTEN), `${misses} misses`);
  }
  const r = listen({ [ID0]: [0x50, 0x50, 0x50, 0x50, 0x54], [ID1]: 0x52 });
  assert.ok(r.what === 'bus' && !sent(r.writes));
});

function fastLoad(regs) {
  const io = scripted(regs);
  const { cpu, ram } = machine(io);
  const name = 'NAME';
  [...name].forEach((c, k) => { ram[0x0300 + k] = c.charCodeAt(0); });
  Object.assign(ram, { [0x93]: 0, [0xb7]: name.length, [0xbb]: 0x00, [0xbc]: 0x03, [0xba]: 8 });
  Object.assign(cpu, { s: 0xfd, x: 1, pc: 0xf4c8 });
  const what = drive(cpu, { stop: (pc) => (pc === 0xf3d5 ? 'stock' : sent(io.writes) ? 'mailbox' : undefined), limit: 100_000 });
  return { what, writes: io.writes };
}

test('gate: the fast LOAD fills the window and LEN only when the handler answers', () => {
  for (const regs of [{}, { 0xde19: 0xd6, 0xde1a: 0x64 }]) assert.deepEqual(fastLoad(regs), { what: 'stock', writes: [] });
  const r = fastLoad(HERE);
  assert.equal(r.what, 'mailbox');
  for (const w of [[LEN, 4], [WIN, 'N'.charCodeAt(0)], [ARG, 8]]) assert.ok(r.writes.some(([a, v]) => a === w[0] && v === w[1]), JSON.stringify(w));
});

// ---- the real serial bus, as the stock IEC routines would drive it ----
// bus: numbers a real drive answers at; dataLow: reads after each DATAHI that find DATA low (-1: for good, a stuck serial port)
function serialBus(cpu, ram, { bus, dataLow }) {
  const s = { log: [], reads: [], cur: null };
  const traps = {
    0xf0a4: rts,                              // the RS-232 NMI check before LISTEN
    0xed11: (c) => {                          // a byte under ATN: LISTEN n, or UNLISTEN $3F
      if (c.a === 0x3f) s.log.push('UNLSN');
      else {
        assert.equal(c.a & 0xe0, 0x20, `byte under ATN $${c.a.toString(16)}`);
        s.cur = c.a & 0x1f;
        s.log.push(`LISTEN ${s.cur}`);
        if (bus.length === 0) ram[ST] |= 0x80;
      }
      rts(c);
    },
    0xed36: (c) => {                          // SECOND ($95)
      s.log.push(`SECOND ${ram[0x95].toString(16).toUpperCase()}`);
      if (!bus.includes(s.cur)) ram[ST] |= 0x80;
      rts(c);
    },
    0xedbe: rts,                              // release ATN
    0xee03: rts,                              // the end of UNLSN
    0xee97: (c) => { s.reads.push(0); rts(c); },   // DATAHI: a new check starts
    0xeea9: (c) => {                          // DEBPIA: C = DATA in
      s.reads[s.reads.length - 1]++;
      if (dataLow >= 0 && s.reads[s.reads.length - 1] > dataLow) c.p |= FLAG.C;
      else c.p &= ~FLAG.C;
      rts(c);
    },
    0xfe1c: (c) => { ram[ST] |= c.a; rts(c); },    // UDST
  };
  return { s, traps };
}

// ---- the lazy bus scan (bus_scan): the run's first LISTEN gets STAT_SCAN, then the numbers nobody answers at are handed out ----

function firstListen({ bus = [], dataLow = 0, need = 2 } = {}) {
  const t = { need, scanning: false, scanned: false, free: [], log: [], stat: BUSY, data: 0 };
  let arg = 0;
  const io = {
    read: (a) => ({ [ID0]: 0x54, [ID1]: 0x52, [STAT]: t.stat, [DATA]: t.data, [MST]: 0 }[a] ?? (a === ARG ? arg : unanswered(a))),
    write: (a, v) => {
      if (a === ARG) arg = v;
      if (a !== CMD) return;
      t.log.push([v, arg]);
      t.data = 0;
      if (v === C_SCAN) { t.scanning = true; t.stat = OK; t.data = t.need; }
      else if (v === C_FREE) {
        t.free.push(arg);
        t.data = Math.max(t.need - t.free.length, 0);
        t.stat = OK;
        if (!t.data) { t.scanning = false; t.scanned = true; }
      } else if (t.scanning) t.stat = NOTMINE; // the scan's own probes go to the real bus
      else if (v === C_LISTEN && !t.scanned) t.stat = SCAN;
      else t.stat = OK;
    },
  };
  const { cpu, ram } = machine(io);
  callFrom(cpu, ram);
  Object.assign(cpu, { a: 8, x: 0x33, y: 0x44, pc: 0xed0c });
  const { s, traps } = serialBus(cpu, ram, { bus, dataLow });
  const JUMPS = { 0xffb1: 0xed0c, 0xff93: 0xedb9, 0xffae: 0xedfe };   // the jump table -> the hooked entries
  for (const [from, to] of Object.entries(JUMPS)) traps[from] = (c) => { c.pc = to; };
  drive(cpu, { traps, stop: (pc) => (pc === RET ? true : undefined) });
  assert.equal(ram[ST], 0, 'ST left set');
  assert.deepEqual([t.log[0], t.log[t.log.length - 1], t.stat], [[C_LISTEN, 8], [C_LISTEN, 8], OK], 'LISTEN sent again after the scan, and taken');
  return { free: t.free, log: s.log, reads: s.reads, mailbox: t.log };
}

test('bus scan: an empty bus, real drives at 8 and 10, one unit waiting', () => {
  let r = firstListen();
  assert.deepEqual([r.free, r.log, r.reads], [[8, 9], ['LISTEN 8', 'LISTEN 9'], [1, 1]]);
  r = firstListen({ bus: [8, 10] });
  assert.deepEqual(r.free, [9, 11]);
  assert.deepEqual(r.log, ['LISTEN 8', 'SECOND 6F', 'UNLSN', 'LISTEN 9', 'SECOND 6F', 'LISTEN 10', 'SECOND 6F', 'UNLSN', 'LISTEN 11', 'SECOND 6F']);
  assert.deepEqual(r.reads, [1, 1, 1, 1]);
  r = firstListen({ need: 1 });
  assert.deepEqual([r.free, r.reads.length], [[8], 1]);
});

test('bus scan: DATA stuck low sends no LISTEN; each number is free after about 1 s of reads', () => {
  const r = firstListen({ bus: [8], dataLow: -1 });
  assert.deepEqual([r.free, r.log], [[8, 9], []]);
  assert.ok(r.reads.length === 2 && r.reads.every((n) => n > 127 * 256 && n <= 128 * 256), JSON.stringify(r.reads));
  assert.ok(!r.mailbox.some(([c]) => c === C_SECOND || c === C_UNLSN));
  const late = firstListen({ bus: [8], dataLow: 3000 });   // a device that lets go of DATA after a while: probed as usual
  assert.deepEqual([late.free, late.reads, late.log[0]], [[9, 10], [3001, 3001, 3001], 'LISTEN 8']);
});

// ---- the power-on banner: the drives' numbers on BASIC's second line ----

// The strings of the stock KERNAL the banner prints (not in this image): the free-bytes ending and the stock line's text
const STOCK_TEXT = { 0xe460: ' BASIC BYTES FREE\r', 0xe49b: '64K RAM SYSTEM  ', 0xe473: '' };

function banner(units, { bus = [], regs = [0xde, 0xde, 0xde, 0xde], dataLow = 0 } = {}) {
  const io = { read: (a) => (a >= 0xde3c && a < 0xde40 ? regs[a - 0xde3c] : unanswered(a)), write: () => { throw new Error('the banner wrote IO'); } };
  const { cpu, ram } = machine(io, units);
  const out = [];
  const { s, traps } = serialBus(cpu, ram, { bus, dataLow });
  Object.assign(traps, {
    0xab1e: (c) => {                          // STROUT A/Y; it clobbers X and Y
      const at = c.a | (c.y << 8);
      if (at in STOCK_TEXT) out.push(STOCK_TEXT[at]);
      else for (let a = at; c.read(a); a++) out.push(String.fromCharCode(c.read(a)));
      c.x = c.y = 0x55;
      rts(c);
    },
    0xffd2: (c) => { out.push(String.fromCharCode(c.a)); rts(c); },
    0xe430: (c) => {                          // INITMS after its JSR at $E42D: the free bytes (LINPRT, no leading space), then $E43D
      out.push(String(((ram[0x37] | (ram[0x38] << 8)) - (ram[0x2b] | (ram[0x2c] << 8))) & 0xffff));
      c.pc = 0xe43d;
    },
  });
  Object.assign(ram, { [0x2b]: 0x01, [0x2c]: 0x08, [0x37]: 0x00, [0x38]: 0xa0 });   // BASIC from $0801 to $A000: 38911 free
  Object.assign(cpu, { s: 0xf0, a: 0x73, y: 0xe4, pc: 0xe42d });   // INITMS's JSR STROUT for the banner string at $E473
  drive(cpu, { traps, stop: (pc) => (pc === 0xa644 ? true : undefined) });   // NEW: the stock code goes on from here
  assert.equal(ram[ST], 0, 'ST left set');
  const text = out.join('');
  assert.ok(text.endsWith('\r'), JSON.stringify(text));
  return { text: text.slice(0, -1), probes: s.log.filter((e) => e.startsWith('LISTEN')).map((e) => Number(e.split(' ')[1])), log: s.log, reads: s.reads };
}

function check(units, bus, field, probes, regs) {
  const r = banner(units, { bus, regs });
  const label = JSON.stringify({ units, bus, regs });
  assert.deepEqual(r.reads, Array(r.probes.length).fill(1), label);   // DATA up: one read before each LISTEN
  assert.equal(r.text, field === null ? ' 64K RAM SYSTEM  38911 BASIC BYTES FREE' : ` 64K RAM  38911 FREE  TDRIVE ${field}`, label);
  assert.equal(r.text.length, 39, label);     // like the stock line: one leading space, 38 characters
  assert.deepEqual(r.probes, probes, label);
  r.log.forEach((e, i) => {                   // every probe is LISTEN n, SECOND $6F, and UNLSN when a drive answers
    if (!e.startsWith('LISTEN') || bus.length === 0) return;
    assert.equal(r.log[i + 1], 'SECOND 6F', label);
    assert.equal(r.log[i + 2] === 'UNLSN', bus.includes(Number(e.split(' ')[1])), label);
  });
}

test('banner: the patch leaves INITMS and the tag as the firmware expects', () => {
  const rom = kernal();
  const text = Buffer.from(rom);
  const tag = text.indexOf('TDUNITS:');
  assert.ok(tag > 0 && text.indexOf('TDUNITS:', tag + 1) < 0, 'exactly one tag');
  assert.deepEqual([rom[tag + 8], rom[tag + 9]], [0, 0], 'built with no units: the stock line');
  assert.deepEqual([rom[0x42d], rom[0x43d], rom[0x49a]], [0x20, 0x4c, 0], 'JSR td_head, JMP td_banner, the banner string cut after the top line');
});

test('banner: the image\'s unit bytes, automatic / fixed / absent, a full bus and two digits', () => {
  check([0, 0], [], null, []);                // as built / no TDrive firmware: the stock line, no bus traffic
  check([0xff, 0xff], [], 'SD 8 USB 9', [8, 9]);
  check([0xff, 0xff], [8, 10], 'SD 9 USB11', [8, 9, 10, 11]);
  check([0xff, 0xfe], [8], 'SD 9 NOUSB', [8, 9]);
  check([0xfe, 0xff], [], 'NOSD USB 8', [8]);
  check([0xfe, 0xfe], [8], 'NOSD NOUSB', []);
  check([0xfe, 12], [], 'NOSD USB12', []);
  check([9, 0xff], [], 'SD 9 USB 8', [8]);
  check([8, 0xff], [9], 'SD 8 USB10', [9, 10]);
  check([0xff, 8], [], 'SD 9 USB 8', [9]);
  check([10, 11], [8], 'SD10 USB11', []);
  check([30, 0xfe], [], 'SD30 NOUSB', []);
  const range = (a, b) => [...Array(b - a)].map((_, i) => a + i);
  check([0xff, 0xff], range(8, 31), 'NOSD NOUSB', range(8, 31));
  check([0xff, 0xff], range(8, 30), 'SD30 NOUSB', range(8, 31));
  check([0xff, 0xff], [...range(8, 19), 20], 'SD19 USB21', range(8, 22));
});

test('banner: a TDrive KERNAL the C64 holds itself takes the TR menu\'s copy, when its tag reads right', () => {
  const R = (sd, usb) => [0xd6, 0x64, sd, usb];
  check([0, 0], [], 'SD 8 USB 9', [8, 9], R(0xff, 0xff));
  check([0, 0], [8, 10], 'SD 9 USB11', [8, 9, 10, 11], R(0xff, 0xff));
  check([0, 0], [8], 'SD 9 USB11', [], R(9, 11));
  check([0, 0], [], 'NOSD USB12', [], R(0xfe, 12));
  check([0, 0], [], 'NOSD NOUSB', [], R(0xfe, 0xfe));
  check([0, 0], [], null, [], [0, 0, 0, 0]);
  check([0, 0], [], null, [], [0xd6, 0x65, 8, 9]);
  check([0, 0], [], null, [], [0xd5, 0x64, 8, 9]);
  check([10, 11], [8], 'SD10 USB11', [], R(0xfe, 0xfe));   // the served image's bytes come first
});

test('banner: a stuck DATA line sends no LISTEN; a device letting go late is probed as usual', () => {
  let r = banner([0xff, 0xff], { bus: [8], dataLow: -1 });
  assert.ok(r.text.endsWith('TDRIVE SD 8 USB 9') && r.log.length === 0, r.text);
  assert.ok(r.reads.length === 2 && r.reads.every((n) => n > 127 * 256 && n <= 128 * 256), JSON.stringify(r.reads));
  r = banner([9, 0xff], { dataLow: -1 });
  assert.ok(r.text.endsWith('TDRIVE SD 9 USB 8') && r.log.length === 0 && r.reads.length === 1, r.text);
  r = banner([0xff, 0xff], { bus: [8], dataLow: 3000 });
  assert.deepEqual([r.text.slice(-17), r.probes, r.reads], ['TDRIVE SD 9 USB10', [8, 9, 10], [3001, 3001, 3001]]);
});
