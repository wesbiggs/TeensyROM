// SPDX-License-Identifier: MIT
// Runs Source/C64/EmuBench's EmuPlot in mos6502.mjs on the real BASIC and KERNAL ROMs, against a
// model of IOH_Debug's live run: the run sets the VIC to bitmap mode as the plot does, the program
// waits for a key, puts the VIC back, and reports what the run took or why it did not finish.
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
const SOURCE = path.join(ROOT, 'Source/C64/EmuBench/source/EmuPlot.asm');
const roms = findRoms();
const skip = (!commandExists('acme') && 'acme is not on PATH') || (!roms && 'no C64 ROMs (install VICE with its ROMs, or set C64_BASIC_ROM, C64_KERNAL_ROM and C64_CHARGEN_ROM)');

const CHROUT = 0xffd2;
const GETIN = 0xffe4;
const RETURN_TO = 0x0400;
const RESULTS = 0xc080;
const VIC_BEFORE = { 0x11: 0x1b, 0x16: 0xc8, 0x18: 0x17, 0x20: 0xf0, 0x21: 0xf1 };
const VIC_PLOT = { 0x11: 0x3b, 0x16: 0xc8, 0x18: 0x1d, 0x20: 0xfe, 0x21: 0xf6 };

function build() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'emuplot-'));
  const prg = path.join(dir, 'EmuPlot.prg');
  const labels = path.join(dir, 'labels');
  const built = spawnSync('acme', ['--vicelabels', labels, '--format', 'cbm', '--outfile', prg, path.basename(SOURCE)],
    { cwd: path.dirname(SOURCE), encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const symbols = Object.fromEntries([...fs.readFileSync(labels, 'utf8').matchAll(/al C:([0-9a-f]+) \.(\w+)/gi)]
    .map((m) => [m[2], parseInt(m[1], 16)]));
  return { prg: fs.readFileSync(prg), symbols };
}

// IOH_Debug's struct FTBench, the fields EmuPlot reads
function block(r) {
  const b = Buffer.alloc(32);
  b.writeUInt8(r.status ?? 0, 0);
  b.writeUInt16LE(r.ms ?? 0, 2);
  b.writeUInt16LE(r.hooks ?? 0, 10);
  b.writeUInt16LE(r.stopPc ?? 0, 20);
  b.writeUInt16LE(r.failed ?? 0, 30);
  return b;
}

// live is what the TR gives: { trStatus } for a refused command, otherwise a block. Returns the
// output, the VIC as the plot was waiting for its key and at the end, and how often GETIN ran.
function run({ prg, symbols }, live, ident = 0x46) {
  const ram = new Uint8Array(0x10000);
  ram.set(prg.subarray(2), prg[0] | prg[1] << 8);
  const vic = new Uint8Array(0x40);
  for (const [r, v] of Object.entries(VIC_BEFORE)) vic[r] = v;
  const ft = new Uint8Array(16);
  ft[0x0f] = ident;
  let output = '', gets = 0, vicWaiting = null;
  const cpu = new Mos6502({
    read(a) {
      if (a >= 0xa000 && a < 0xc000) return roms.basic[a - 0xa000];
      if (a >= 0xe000) return roms.kernal[a - 0xe000];
      if (a >= 0xdef0 && a <= 0xdeff) return ft[a - 0xdef0];
      if (a >= 0xd000 && a < 0xd400) return vic[a & 0x3f];
      return ram[a];
    },
    write(a, v) {
      if (a === 0xdef1) { ft[1] = v; return; }
      if (a === 0xdef0) {
        if (v !== 3 || ft[1] !== 10) { ft[0] = 6; return; }
        if (live.trStatus) { ft[0] = live.trStatus; return; }
        if (!live.status) for (const [r, x] of Object.entries(VIC_PLOT)) vic[r] = x;
        ram.set(block(live), RESULTS);
        ft[0] = 2;
        return;
      }
      if (a >= 0xd000 && a < 0xd400) { vic[a & 0x3f] = v; return; }
      if (a < 0xd000 || a >= 0xe000) ram[a] = v;
    },
  });
  const rts = () => { cpu.p &= ~FLAG.C; cpu.pc = (cpu.pull16() + 1) & 0xffff; };
  cpu.s = 0xff;
  cpu.pc = symbols.SysAddress;
  cpu.push16(RETURN_TO - 1);
  for (let i = 0; i < 5_000_000 && cpu.pc !== RETURN_TO; i++) {
    if (cpu.pc === CHROUT) {
      output += String.fromCharCode(cpu.a);
      rts();
      continue;
    }
    if (cpu.pc === GETIN) {
      gets++;
      vicWaiting = Object.fromEntries(Object.keys(VIC_BEFORE).map((r) => [r, vic[r]]));
      cpu.a = gets < 3 ? 0 : 0x20;
      cpu.p = (cpu.p & ~FLAG.Z) | (cpu.a ? 0 : FLAG.Z);
      rts();
      continue;
    }
    cpu.step();
  }
  assert.equal(cpu.pc, RETURN_TO, 'the program did not finish');
  const vicAfter = Object.fromEntries(Object.keys(VIC_BEFORE).map((r) => [r, vic[r]]));
  return { out: output.replace(/\r/g, '\n'), gets, vicWaiting, vicAfter };
}

test('EmuPlot keeps the plot up until a key, puts the VIC back, and reports the run', { skip }, () => {
  const r = run(build(), { ms: 1887, hooks: 62882 });
  assert.equal(r.gets, 3);
  assert.deepEqual(r.vicWaiting, VIC_PLOT, 'the plot was not on screen while it waited');
  assert.deepEqual(r.vicAfter, VIC_BEFORE);
  assert.match(r.out, /\x93THE SINE PLOT ON THE TEENSY, RUN TO\nDONE, MS 1887\nFLOAT ROUTINES ANSWERED IN C 62882\n$/);
  assert.doesNotMatch(r.out, /FAILED/);
  assert.match(run(build(), { ms: 1900, hooks: 62882, failed: 12 }).out, /LIVE WRITES THAT FAILED 12\n$/);
});

test('EmuPlot says why a run did not finish, without waiting for a key', { skip }, () => {
  for (const [live, expected] of [
    [{ trStatus: 6 }, /TR STATUS 6$/],
    [{ status: 2, stopPc: 0xa480 }, /STOPPED AT \$A480$/],
    [{ status: 1, stopPc: 0xb8d2 }, /TIME LIMIT AT \$B8D2$/],
    [{ status: 3 }, /NO MEMORY FOR THE EMULATOR$/],
  ]) {
    const r = run(build(), live);
    assert.match(r.out, expected);
    assert.equal(r.gets, 0);
    assert.deepEqual(r.vicAfter, VIC_BEFORE);
  }
});

test('EmuPlot says so when the Debug handler is not answering', { skip }, () => {
  assert.match(run(build(), {}, 0xff).out, /NO EMULATOR BENCHMARK AT \$DEF0/);
});
