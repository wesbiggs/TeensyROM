// SPDX-License-Identifier: MIT
// The TR menu's launch-time bus probe (TDriveProbe in MainMenu.asm) on the in-repo 6502, for what an emulator with real 1541s
// cannot show: a serial DATA line stuck low. The routine, from its comment line to TDriveDataUp's rts, is assembled with ACME into
// a small harness with IO1 as RAM at $C900. LISTEN / SECOND / UNLSN are played by address, CIA 2's $DD00 answers DATA in
// (bit 7), and a store to the control register plays the Teensy as TDrive_ProbeStep() does (two units waiting; a number with $40
// added was not probed). Ported from teensyrom-tdrive's tests/test_menuprobe.py.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { Mos6502 } from '../lib/mos6502.mjs';
import { commandExists } from '../lib/toolchain.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const IO1 = 0xc900;
const SCRATCH = IO1 + 41;
const CONTROL = IO1 + 4;
const PRESTART = 24;
const DONE = 0xc9ff;
const ST = 0x90;
const CIA2 = 0xdd00;
const STUCK = 0x40;
const END = 0xff;
const RET = 0x1234;

const HARNESS = `
   IO1Port = $c900
   rwRegScratch = 41
   wRegControl = 4
   rCtlKERNALPreStartWAIT = 24
* = $c000
   lda #0
   sta rwRegScratch+IO1Port
   lda #rCtlKERNALPreStartWAIT
   sta wRegControl+IO1Port
   jsr WaitForTRDots
   jsr TDriveProbe
   lda #$42
   sta $c9ff
   rts
WaitForTRDots:  ;the Teensy (this test) answers at the store to the control register
   rts
!src "probe.asm"
`;

function assemble() {
  const menu = fs.readFileSync(path.join(root, 'Source/C64/MainMenuCRT/source/MainMenu.asm'), 'utf8').replaceAll('\r\n', '\n');
  const start = menu.indexOf(';TDrive: with a TDrive Special IO and a virtual drive without a fixed number');
  const tail = 'TDriveDataUpDone:\n   rts\n';
  const end = menu.indexOf(tail, start);
  assert.ok(start >= 0 && end > start, 'TDriveProbe and TDriveDataUp in MainMenu.asm');
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'tdrive-menuprobe-'));
  try {
    fs.writeFileSync(path.join(dir, 'probe.asm'), menu.slice(start, end + tail.length));
    fs.writeFileSync(path.join(dir, 'h.asm'), HARNESS);
    const r = spawnSync('acme', ['-f', 'plain', '-o', 'h.bin', 'h.asm'], { cwd: dir, encoding: 'utf8' });
    assert.equal(r.status, 0, r.stdout + r.stderr);
    return fs.readFileSync(path.join(dir, 'h.bin'));
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
}

// bus: numbers a real drive answers at; dataLow: $DD00 reads after each write that find DATA low (-1: for good)
// -> numbers offered, bus log, $DD00 reads of each check
function probe(code, { bus = [], dataLow = 0, need = 2 } = {}) {
  const ram = new Uint8Array(0x10000);
  ram.set(code, 0xc000);
  ram[SCRATCH] = 0x77;                        // a stale value: the harness clears it
  const offered = [];
  const reads = [];
  let left = 0;
  const cpu = new Mos6502({
    read: (a) => {
      if (a !== CIA2) return ram[a];
      if (!reads.length) reads.push(0);
      reads[reads.length - 1]++;
      const low = dataLow < 0 || reads[reads.length - 1] <= dataLow;
      return (ram[a] & 0x3f) | (low ? 0 : 0x80) | 0x40;
    },
    write: (a, v) => {
      if (a === CIA2) reads.push(0);
      ram[a] = v;
      if (a === CONTROL && v === PRESTART) {  // KERNALPreStart() -> TDrive_ProbeStep() / TD_ProbeBegin()
        const s = ram[SCRATCH];
        if (s === 0) left = need;
        else {
          offered.push(s);
          left = s === END ? 0 : Math.max(left - 1, 0);
        }
        ram[SCRATCH] = left;
      }
    },
  });
  cpu.s = 0xfd;
  ram[0x1ff] = (RET - 1) >> 8;
  ram[0x1fe] = (RET - 1) & 0xff;
  cpu.pc = 0xc000;
  const log = [];
  let cur = null;
  const rts = () => {
    const lo = ram[0x100 | ((cpu.s + 1) & 0xff)];
    const hi = ram[0x100 | ((cpu.s + 2) & 0xff)];
    cpu.s = (cpu.s + 2) & 0xff;
    cpu.pc = ((lo | (hi << 8)) + 1) & 0xffff;
  };
  for (let i = 0; ; i++) {
    assert.ok(i < 6_000_000, `no end: ${log}`);
    const pc = cpu.pc;
    if (pc === RET) break;
    if (pc === 0xffb1) {
      cur = cpu.a;
      log.push(`LISTEN ${cpu.a}`);
      if (!bus.length) ram[ST] |= 0x80;
      rts();
    } else if (pc === 0xff93) {
      log.push(`SECOND ${cpu.a.toString(16).toUpperCase()}`);
      if (!bus.includes(cur)) ram[ST] |= 0x80;
      rts();
    } else if (pc === 0xffae) {
      log.push('UNLSN');
      rts();
    } else {
      assert.ok(pc >= 0xc000 && pc < 0xc000 + code.length, `ran off at $${pc.toString(16)}`);
      cpu.step();
    }
  }
  assert.deepEqual([ram[DONE], ram[SCRATCH]], [0x42, 0]);
  return { offered, log, reads: reads.slice(1).filter((n) => n) };
}

const inCi = !['', '0', 'false'].includes(process.env.CI ?? '');
const skip = !commandExists('acme') && !inCi && 'acme is not on PATH';

test('menu probe: an empty bus, drives at 8 and 10, every number taken, nothing to probe', { skip }, () => {
  assert.ok(commandExists('acme'), 'CI installs ACME, so this test must not skip there');
  const code = assemble();
  let r = probe(code);
  assert.deepEqual([r.offered, r.log], [[8, 9], ['LISTEN 8', 'LISTEN 9']]);
  r = probe(code, { bus: [8, 10] });
  assert.deepEqual([r.offered, r.log.filter((e) => e === 'UNLSN').length], [[9, 11], 2]);
  r = probe(code, { bus: [...Array(23)].map((_, i) => 8 + i) });
  assert.deepEqual([r.offered, r.log.filter((e) => e === 'UNLSN').length], [[END], 23]);
  r = probe(code, { need: 0 });
  assert.deepEqual([r.offered, r.log], [[], []]);
});

// about 1 s per number: 200 x 256 rounds of 19 cycles, two $DD00 reads each (a count can hold one more: the next check's read
// before its store; the first round's X is whatever it was)
test('menu probe: DATA stuck low sends no LISTEN and offers each number with $40; DATA let go late is probed', { skip }, () => {
  const code = assemble();
  let r = probe(code, { bus: [8], dataLow: -1 });
  assert.deepEqual([r.offered, r.log], [[8 | STUCK, 9 | STUCK], []]);
  assert.ok(r.reads.length === 2 && r.reads.every((n) => Math.floor(n / 2) > 199 * 256 && Math.floor(n / 2) <= 200 * 256), JSON.stringify(r.reads));
  r = probe(code, { bus: [8], dataLow: 3000 });
  assert.deepEqual([r.offered, r.log[0]], [[9, 10], 'LISTEN 8']);
});
