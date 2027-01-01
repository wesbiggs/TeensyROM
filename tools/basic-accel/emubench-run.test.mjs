// SPDX-License-Identifier: MIT
// Runs Source/C64/EmuBench in mos6502.mjs on the real BASIC and KERNAL ROMs, against a model of
// IOH_Debug's emulator benchmark that writes the results a run gives, so the program's report
// is checked off the board: the figures, the bitmap check, and each way a run can fail.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { Mos6502, FLAG } from '../lib/mos6502.mjs';
import { commandExists } from '../lib/toolchain.mjs';
import { findRoms } from './emu-model.mjs';

const ROOT = path.resolve(import.meta.dirname, '../..');
const SOURCE = path.join(ROOT, 'Source/C64/EmuBench/source/EmuBench.asm');
const roms = findRoms();
const skip = (!commandExists('acme') && 'acme is not on PATH') || (!roms && 'no C64 ROMs (install VICE with its ROMs, or set C64_BASIC_ROM, C64_KERNAL_ROM and C64_CHARGEN_ROM)');

const CHROUT = 0xffd2;
const PLOT = 0xfff0;
const RETURN_TO = 0x0400;
const RESULTS = 0xc000;
const EXPECTED = 0xf4b7cd00;

function build() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'emubench-'));
  const prg = path.join(dir, 'EmuBench.prg');
  const labels = path.join(dir, 'labels');
  const built = spawnSync('acme', ['--vicelabels', labels, '--format', 'cbm', '--outfile', prg, path.basename(SOURCE)],
    { cwd: path.dirname(SOURCE), encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const symbols = Object.fromEntries([...fs.readFileSync(labels, 'utf8').matchAll(/al C:([0-9a-f]+) \.(\w+)/gi)]
    .map((m) => [m[2], parseInt(m[1], 16)]));
  return { prg: fs.readFileSync(prg), symbols };
}

const hundredths = (v) => Math.round((v ?? 0) * 100) % 100;

// IOH_Debug's struct FTBench
function block(r) {
  const b = Buffer.alloc(32);
  b.writeUInt8(r.status ?? 0, 0);
  b.writeUInt8(hundredths(r.irq), 1);
  b.writeUInt16LE(r.ms ?? 0, 2);
  b.writeUInt16LE(Math.floor(r.speed ?? 0), 4);
  b.writeUInt8(hundredths(r.speed), 6);
  b.writeUInt8(hundredths(r.mips), 7);
  b.writeUInt16LE(Math.floor(r.mips ?? 0), 8);
  b.writeUInt16LE(r.hooks ?? 0, 10);
  b.writeUInt32LE(r.bitmap ?? EXPECTED, 12);
  b.writeUInt16LE(0x3d56, 16);
  b.writeUInt16LE(0xc70a, 18);
  b.writeUInt16LE(r.stopPc ?? 0, 20);
  b.writeUInt16LE(r.hookNs ?? 0, 22);
  b.writeUInt16LE(Math.floor(r.irq ?? 0), 24);
  b.writeUInt16LE(r.irqNs ?? 0, 26);
  b.writeUInt16LE(r.hookMs ?? 0, 28);
  return b;
}

// runs[k] is what the TR gives run k: { trStatus } for a refused command, otherwise a block. The
// screen is lines of characters, so PLOT's columns show; it grows rather than scrolls.
function run({ prg, symbols }, runs, ident = 0x46) {
  const ram = new Uint8Array(0x10000);
  ram.set(prg.subarray(2), prg[0] | prg[1] << 8);
  const ft = new Uint8Array(16);
  ft[0x0f] = ident;
  let lines = [[]], row = 0, col = 0;
  const cpu = new Mos6502({
    read(a) {
      if (a >= 0xa000 && a < 0xc000) return roms.basic[a - 0xa000];
      if (a >= 0xe000) return roms.kernal[a - 0xe000];
      if (a >= 0xdef0 && a <= 0xdeff) return ft[a - 0xdef0];
      return ram[a];
    },
    write(a, v) {
      if (a === 0xdef1) { ft[1] = v; return; }
      if (a === 0xdef0) {
        const k = ft[1] - 6;
        const r = runs[k];
        if (v !== 3 || !r) { ft[0] = 6; return; }
        if (r.trStatus) { ft[0] = r.trStatus; return; }
        ram.set(block(r), RESULTS + 32 * k);
        ft[0] = 2;
        return;
      }
      if (a < 0xd000 || a >= 0xe000) ram[a] = v;
    },
  });
  const rts = () => { cpu.p &= ~FLAG.C; cpu.pc = (cpu.pull16() + 1) & 0xffff; };
  cpu.s = 0xff;
  cpu.pc = symbols.SysAddress;
  cpu.push16(RETURN_TO - 1);
  for (let i = 0; i < 5_000_000 && cpu.pc !== RETURN_TO; i++) {
    if (cpu.pc === CHROUT) {
      if (cpu.a === 0x0d) { row++; col = 0; }
      else if (cpu.a === 0x93) { lines = [[]]; row = col = 0; }
      else {
        lines[row] ??= [];
        lines[row][col++] = String.fromCharCode(cpu.a);
        if (col === 40) { row++; col = 0; }
      }
      rts();
      continue;
    }
    if (cpu.pc === PLOT) {
      const get = cpu.p & FLAG.C;
      if (get) { cpu.x = row; cpu.y = col; }
      else { row = cpu.x; col = cpu.y; }
      rts();
      continue;
    }
    cpu.step();
  }
  assert.equal(cpu.pc, RETURN_TO, 'the program did not finish');
  return Array.from({ length: lines.length }, (_, k) => Array.from(lines[k] ?? [], (c) => c ?? ' ').join('').trimEnd()).join('\n');
}

test('EmuBench reports the four runs in a table, the ROMs and the bitmap check', { skip }, () => {
  const out = run(build(), [
    { ms: 4037, speed: 16.8, mips: 5.05, irq: 31.24, irqNs: 412 },
    { ms: 2651, speed: 16.95, mips: 5.07, hooks: 62882, hookNs: 19100, hookMs: 1201, irq: 30.5, irqNs: 410 },
    { ms: 2100, speed: 32.3, mips: 9.71, irq: 31, irqNs: 409 },
    { ms: 900, speed: 33, mips: 9.9, hooks: 62882, hookNs: 4000, hookMs: 251, irq: 31.02, irqNs: 411 },
  ]);
  if (process.env.SHOW_OUTPUT) console.log(out);
  assert.match(out, /ROMS READ: BASIC \$3D56 KERNAL \$C70A/);
  const table = [
    'CODE IN      FLASH  FLASH  ITCM   ITCM',
    'FLOATS IN    6502   C      6502   C',
    'RUN, MS      4037   2651   2100   900',
    'X 1MHZ 6502  16.80  16.95  32.30  33.00',
    'MIPS         5.05   5.07   9.71   9.90',
    'HOOK CALLS   0      62882  0      62882',
    'NS A HOOK    0      19100  0      4000',
    'IN HOOKS, MS 0      1201   0      251',
    'IRQ, %       31.24  30.50  31.00  31.02',
    'NS AN IRQ    412    410    409    411',
    'BITMAP       OK     OK     OK     OK',
  ].join('\n');
  assert.ok(out.includes(table), out);
  assert.doesNotMatch(out, /STATUS|STOPPED|LIMIT|MEMORY|BITMAP \$/);
});

test('EmuBench notes a bitmap that differs, a run that stopped, and a refused command', { skip }, () => {
  const out = run(build(), [
    { status: 2, stopPc: 0xa480 },
    { bitmap: 0x12345678 },
    { trStatus: 6 },
    { trStatus: 4 },
  ]);
  assert.match(out, /RUN, MS +0\n/);
  assert.match(out, /BITMAP +BAD\n/);
  assert.match(out, /FLASH, 6502: STOPPED AT \$A480\nFLASH, C: BITMAP \$12345678\nITCM, 6502: TR STATUS 6\nITCM, C: TR STATUS 4/);
  const limits = run(build(), [{ status: 1, stopPc: 0xb8d2 }, { status: 3 }, {}, {}]);
  assert.match(limits, /FLASH, 6502: TIME LIMIT AT \$B8D2\nFLASH, C: NO MEMORY FOR THE EMULATOR/);
});

test('EmuBench says so when the Debug handler is not answering', { skip }, () => {
  assert.match(run(build(), [], 0xff), /NO EMULATOR BENCHMARK AT \$DEF0/);
});
