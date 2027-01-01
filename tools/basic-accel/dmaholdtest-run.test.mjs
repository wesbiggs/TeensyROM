// SPDX-License-Identifier: MIT
// Runs Source/C64/DMAHoldTest in mos6502.mjs on the real BASIC and KERNAL ROMs, against a model
// of IOH_Debug's cycled hold that records what it was asked for, may damage RAM as a held C64
// does, and reports its own counts. That checks the program's input, screen set-up, controls
// and damage count before it meets a board.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { Mos6502, FLAG } from '../lib/mos6502.mjs';
import { commandExists } from '../lib/toolchain.mjs';
import { findBasicRom } from './float-cases.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const SOURCE = path.join(root, 'Source/C64/DMAHoldTest/source/DMAHoldTest.asm');
const KERNAL = '/usr/share/vice/C64/kernal-901227-03.bin';

const basic = findBasicRom();
const skip = (!commandExists('acme') && 'acme is not on PATH') || (!basic && 'no C64 BASIC ROM') ||
  (!fs.existsSync(KERNAL) && `no KERNAL ROM at ${KERNAL}`);

const CHROUT = 0xffd2;
const CHRIN = 0xffcf;
const GETIN = 0xffe4;
const RETURN_TO = 0x0400;

function build() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'dmaholdtest-'));
  const prg = path.join(dir, 'DMAHoldTest.prg');
  const labels = path.join(dir, 'labels');
  const built = spawnSync('acme', ['--vicelabels', labels, '--format', 'cbm', '--outfile', prg, path.basename(SOURCE)],
    { cwd: path.dirname(SOURCE), encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const symbols = Object.fromEntries([...fs.readFileSync(labels, 'utf8').matchAll(/al C:([0-9a-f]+) \.(\w+)/gi)]
    .map((m) => [m[2], parseInt(m[1], 16)]));
  return { prg: fs.readFileSync(prg), symbols };
}

// typed: the lines CHRIN returns; damage(ram): what the hold does to RAM; status and counts
// ([changed, put back]): what the TR reports
function run({ prg, symbols }, typed, { damage = () => {}, status = 2, counts = [0, 0] } = {}) {
  const kernal = fs.readFileSync(KERNAL);
  const ram = new Uint8Array(0x10000);
  ram.set(prg.subarray(2), prg[0] | prg[1] << 8);
  const ft = new Uint8Array(16);
  ft[0x0f] = 0x46;
  const vic = { 0x11: 0x1b, 0x18: 0x15 };
  const holds = [];
  let input = [...typed.join('\r') + '\r'].map((c) => c.charCodeAt(0));
  let output = '';

  const cpu = new Mos6502({
    read(a) {
      if (a >= 0xa000 && a < 0xc000) return basic[a - 0xa000];
      if (a >= 0xe000) return kernal[a - 0xe000];
      if (a >= 0xd000 && a < 0xd040) return vic[a & 0x3f] ?? 0;
      if (a >= 0xdef0 && a <= 0xdeff) return ft[a - 0xdef0];
      return ram[a];
    },
    write(a, v) {
      if (a >= 0xd000 && a < 0xd040) { vic[a & 0x3f] = v; return; }
      if (a === 0xdef0) {
        holds.push({ routine: ft[1], floatuS: ft[2] | ft[3] << 8, driveuS: ft[4] | ft[5] << 8,
          bitmap: !!(vic[0x11] & 0x20) && !!(vic[0x18] & 0x08) });
        damage(ram);
        ft.set([counts[0] & 0xff, counts[0] >> 8, counts[1] & 0xff, counts[1] >> 8], 2);
        ft[0] = status;
        return;
      }
      if (a > 0xdef0 && a <= 0xdeff) { ft[a - 0xdef0] = v; return; }
      if (a < 0xa000 || (a >= 0xc000 && a < 0xd000)) ram[a] = v;
    },
  });
  const ret = (a, flags) => {
    cpu.a = a;
    cpu.p = (cpu.p & ~(FLAG.C | FLAG.Z | FLAG.N)) | flags | (a ? 0 : FLAG.Z) | (a & FLAG.N);
    cpu.pc = (cpu.pull16() + 1) & 0xffff;
  };
  cpu.s = 0xff;
  cpu.pc = symbols.SysAddress;
  cpu.push16(RETURN_TO - 1);
  let jiffies = 0;
  for (let i = 0; i < 5_000_000 && cpu.pc !== RETURN_TO; i++) {
    if (i % 200 === 0) { jiffies++; ram[0xa2] = jiffies & 0xff; ram[0xa1] = jiffies >> 8 & 0xff; ram[0xa0] = jiffies >> 16; }
    if (cpu.pc === CHROUT) { output += String.fromCharCode(cpu.a); ret(cpu.a, 0); continue; }
    if (cpu.pc === CHRIN) { assert.ok(input.length, `CHRIN past the typed input:\n${output}`); ret(input.shift(), 0); continue; }
    if (cpu.pc === GETIN) { ret(0x20, 0); continue; }
    cpu.step();
  }
  assert.equal(cpu.pc, RETURN_TO, 'the program did not finish');
  return { holds, output: output.replace(/\r/g, '\n'), vic, jiffies };
}

test('DMAHoldTest asks for the hold it was given, on the bitmap, and finds nothing changed', { skip }, () => {
  const r = run(build(), ['1', '1500', '250'], { counts: [3, 2] });
  assert.deepEqual(r.holds, [{ routine: 90, floatuS: 1500, driveuS: 250, bitmap: true }]);
  assert.match(r.output, /float 1500 us, drive 250 us/i);
  assert.match(r.output, /tr: 3 bytes changed in 44k,\n +2 outside the screen put back/i);
  assert.match(r.output, /\n0 screen bytes changed/i);
  assert.equal(r.vic[0x11], 0x1b, 'text mode back');
  assert.equal(r.vic[0x18], 0x15);
});

test('DMAHoldTest counts the bytes a hold changed, in the bitmap and its colors', { skip }, () => {
  const r = run(build(), ['1', '3000', '0'], { damage: (ram) => {
    for (let row = 0x2017; row < 0x4000; row += 0x80) ram[row] |= 0x20;
    ram[0x0497] = 0x30;
  } });
  assert.match(r.output, /\n65 screen bytes changed/i);
  assert.match(r.output, /2017=20\n2097=20\n2117=20\n2197=20\n/i);
  assert.doesNotMatch(r.output, /0497/i, 'only the first four listed');
});

test('DMAHoldTest asks again for a number it cannot take', { skip }, () => {
  const r = run(build(), ['0', '4', '1', '', 'abc', '0', '70000', '65535', '1 2']);
  assert.deepEqual(r.holds.map((h) => [h.floatuS, h.driveuS]), [[65535, 12]]);
  assert.equal(r.output.match(/2 driven only/gi).length, 3);
  assert.equal(r.output.match(/float us/gi).length, 5);
});

test('DMAHoldTest\'s driven control asks for a hold with no floating phase', { skip }, () => {
  const r = run(build(), ['2'], { counts: [0, 0] });
  assert.deepEqual(r.holds, [{ routine: 90, floatuS: 0, driveuS: 0, bitmap: true }]);
  assert.match(r.output, /driven only, 10 s\ntr: 0 bytes changed/i);
});

test('DMAHoldTest\'s no-hold control waits 20 s without the TR', { skip }, () => {
  const r = run(build(), ['3']);
  assert.deepEqual(r.holds, []);
  assert.ok(r.jiffies >= 1200, `waited ${r.jiffies} jiffies`);
  assert.match(r.output, /no hold, 20 s\n0 screen bytes changed/i);
  assert.doesNotMatch(r.output, /tr:/i);
});

test('DMAHoldTest reports a status other than done', { skip }, () => {
  const r = run(build(), ['1', '10', '10'], { status: 7 });
  assert.match(r.output, /tr status 7/i);
});
