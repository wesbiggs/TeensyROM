// SPDX-License-Identifier: MIT
// Runs Source/C64/TeensyCPU's wedge in mos6502.mjs on the real BASIC and KERNAL ROMs:
// statements other than RUN go to the ROM as before, RUN goes to the ROM when no TR+ answers or
// it refuses, and otherwise hands over to a model of IOH_TeensyCPU's run, which reads the
// wedge's mailbox and hands back as EmuBench.h's EmuBenchHandBack does.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { Mos6502, FLAG } from '../lib/mos6502.mjs';
import { commandExists } from '../lib/toolchain.mjs';
import { findRoms } from './emu-model.mjs';
import { tokenize } from './basic-tokenize.mjs';

const ROOT = path.resolve(import.meta.dirname, '../..');
const SOURCE = path.join(ROOT, 'Source/C64/TeensyCPU/source/TeensyCPU.asm');
const roms = findRoms();
const skip = (!commandExists('acme') && 'acme is not on PATH') || (!roms && 'no C64 ROMs (install VICE with its ROMs, or set C64_BASIC_ROM, C64_KERNAL_ROM and C64_CHARGEN_ROM)');

const CHROUT = 0xffd2;
const CHRIN = 0xffcf;
const MAIN = 0xa480;
const MB_SP = 0x2fe;
const MB_PORT = 0x2ff;

function build() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'teensycpu-'));
  const prg = path.join(dir, 'TeensyCPU.prg');
  const labels = path.join(dir, 'labels');
  const built = spawnSync('acme', ['--vicelabels', labels, '--format', 'cbm', '--outfile', prg, path.basename(SOURCE)],
    { cwd: path.dirname(SOURCE), encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const symbols = Object.fromEntries([...fs.readFileSync(labels, 'utf8').matchAll(/al C:([0-9a-f]+) \.(\w+)/gi)]
    .map((m) => [m[2], parseInt(m[1], 16)]));
  return { prg: fs.readFileSync(prg), symbols };
}

// A C64 with BASIC initialized as the KERNAL leaves it at READY, its screen editor replaced by
// CHRIN and CHROUT hooks (which print a number's trailing space as a cursor right, $1D). tr(cpu, ram) answers the run command with a status, or null for no TR+.
// CIA1's timer interrupt is pending when the TR+ lets go, as it is after any hold of a jiffy or more.
function c64(tr) {
  const ram = new Uint8Array(0x10000);
  const ft = new Uint8Array(16);
  let output = '', input = '', calls = 0, irq = false;
  const cpu = new Mos6502({
    read(a) {
      if (a >= 0xa000 && a < 0xc000) return roms.basic[a - 0xa000];
      if (a >= 0xe000) return roms.kernal[a - 0xe000];
      if (a >= 0xdef0 && a <= 0xdeff) return tr ? ft[a - 0xdef0] : 0xff;
      return ram[a];
    },
    write(a, v) {
      if (a === 0xdef0) {
        if (!tr) return;
        calls++;
        ft[0] = v === 1 ? tr(cpu, ram) : 4;
        irq = true;
        return;
      }
      if (a < 0xd000 || a >= 0xe000) ram[a] = v;
    },
  });
  ft[0x0f] = 0x43;
  const rts = () => { cpu.pc = (cpu.pull16() + 1) & 0xffff; };
  const call = (at) => {
    cpu.push16(0xfffe);
    cpu.pc = at;
    for (let i = 0; i < 1_000_000 && cpu.pc !== 0xffff; i++) step();
    assert.equal(cpu.pc, 0xffff, `$${at.toString(16)} did not return`);
  };
  const step = () => {
    if (irq && !(cpu.p & FLAG.I)) { irq = false; cpu.irq(); }
    if (cpu.pc === CHROUT) { output += String.fromCharCode(cpu.a); cpu.p &= ~FLAG.C; rts(); return; }
    if (cpu.pc === CHRIN) {
      cpu.a = input ? input.charCodeAt(0) : 13;
      input = input.slice(1);
      cpu.p &= ~FLAG.C;
      rts();
      return;
    }
    cpu.step();
  };
  cpu.s = 0xfa;
  ram[0x282] = 0x08; // MEMBOT, MEMTOP: $0800, $A000
  ram[0x284] = 0xa0;
  ram[0x91] = 0xff;  // no STOP key
  ram[0xdc00] = ram[0xdc01] = 0xff;
  ram[1] = 0x37;
  call(0xfd15);      // RESTOR: the KERNAL's vectors
  call(0xe453);      // BASIC's vectors
  call(0xe3bf);      // BASIC's zero page, CHRGET, the memory pointers
  return {
    cpu, ram,
    get calls() { return calls; },
    sys(at) { output = ''; call(at); return output; },
    load(listing) {
      const prg = typeof listing === 'string' ? tokenize(listing) : listing;
      ram.set(prg.subarray(2), 0x0801);
      const end = 0x0801 + prg.length - 2;
      for (const a of [0x2d, 0x2f, 0x31]) { ram[a] = end & 0xff; ram[a + 1] = end >> 8; }
    },
    // Types a line at READY; returns the output up to the next READY, and the 6502 there
    type(line) {
      output = '';
      input = `${line.toUpperCase()}\r`;
      cpu.pc = MAIN;
      cpu.step();
      for (let i = 0; i < 5_000_000 && cpu.pc !== MAIN; i++) step();
      assert.equal(cpu.pc, MAIN, `no READY: ${JSON.stringify(output)}`);
      return output.replace(/\r/g, '\n');
    },
  };
}

// The routine's contract with the wedge, as EmuBench.h's EmuBenchCaught and EmuBenchHandBack keep it
function handBack(ram, to) {
  let s = ram[MB_SP];
  for (const v of [to.pc >> 8, to.pc & 0xff, to.p, to.a, to.x, to.y]) ram[0x100 | s--] = v;
  ram[MB_SP] = s;
  ram[MB_PORT] = to.port;
}

const LISTING = '10 a=5\n20 print a*3\n';

test('TeensyCPU puts its wedge in and takes it out, and statements still run on the ROM', { skip }, () => {
  const { prg, symbols } = build();
  const m = c64(null);
  m.ram.set(prg.subarray(2), 0x0801);
  assert.match(m.sys(symbols.SysAddress), /NO TR\+ ANSWERS/);
  assert.equal(m.ram[0x308] | m.ram[0x309] << 8, 0x02a7);
  assert.doesNotMatch(m.type('list'), /2026/, 'TeensyCPU left its own program behind');
  m.load(LISTING);
  assert.match(m.type('run'), /^\n 15\x1d\n/);
  assert.match(m.type('print 2+2'), /^\n 4\x1d\n/);
  m.ram.set(prg.subarray(2), 0x0801);
  assert.match(m.sys(symbols.SysAddress), /RUN RUNS ON THIS C64 AGAIN/);
  assert.equal(m.ram[0x308] | m.ram[0x309] << 8, 0xa7e4);
});

test('RUN runs on the ROM when the TR+ refuses it', { skip }, () => {
  const { prg } = build();
  const m = c64(() => 3);
  m.load(prg);
  assert.match(m.type('run'), /RUN RUNS ON THE TEENSY/);
  assert.doesNotMatch(m.type('list'), /2026/);
  m.load(LISTING);
  assert.match(m.type('run'), /^\n 15\x1d\n/);
  assert.equal(m.calls, 1);
});

test('RUN hands the C64 over with its stack and $01, and the 6510 goes on where the TR+ hands back', { skip }, () => {
  const { prg, symbols } = build();
  let caught;
  const m = c64((cpu, ram) => {
    caught = { sp: ram[MB_SP], port: ram[MB_PORT], s: cpu.s };
    // the program ran on the Teensy, and ends in machine code the 6510 runs: LDA #$55 / STA $0400 / JMP READY
    ram.set([0xa9, 0x55, 0x8d, 0x00, 0x04, 0x4c, MAIN & 0xff, MAIN >> 8], 0xc000);
    handBack(ram, { pc: 0xc000, p: FLAG.U | FLAG.C, a: 1, x: 2, y: 3, port: 0x36 });
    return 2;
  });
  m.ram.set(prg.subarray(2), 0x0801);
  m.sys(symbols.SysAddress);
  m.load(LISTING);
  const sBefore = m.cpu.s;
  assert.equal(m.type('run'), '\n', 'the program ran on the 6510');
  assert.equal(caught.port, 0x37);
  assert.equal(caught.sp, sBefore, 'GONE runs a direct-mode statement with nothing of its own on the stack');
  assert.equal(m.ram[0x400], 0x55);
  assert.equal(m.ram[1], 0x36);
  assert.equal(m.cpu.x, 2);
  assert.equal(m.cpu.y, 3);
  assert.equal(m.cpu.s, caught.sp, 'the stack as the program left it');
});
