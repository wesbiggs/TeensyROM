// SPDX-License-Identifier: MIT
// Runs Source/C64/DMARaceTest in mos6502.mjs against a model of IOH_Debug's race routine that
// records the screen it was given and writes the results block back, as the TR does by DMA. That
// checks the menu, the screen set-up each mode needs, the routine asked for, the registers put
// back and the printout before the program meets a board. CHROUT, GETIN and BASIC's LINPRT are
// answered here, so no ROM is needed.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { Mos6502, FLAG } from '../lib/mos6502.mjs';
import { commandExists } from '../lib/toolchain.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const SOURCE = path.join(root, 'Source/C64/DMARaceTest/source/DMARaceTest.asm');
const skip = !commandExists('acme') && 'acme is not on PATH';

const CHROUT = 0xffd2;
const GETIN = 0xffe4;
const LINPRT = 0xbdcd;
const RETURN_TO = 0x0400;
const RESULTS = 0xc000;

function build() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'dmaracetest-'));
  const prg = path.join(dir, 'DMARaceTest.prg');
  const labels = path.join(dir, 'labels');
  const built = spawnSync('acme', ['--vicelabels', labels, '--format', 'cbm', '--outfile', prg, path.basename(SOURCE)],
    { cwd: path.dirname(SOURCE), encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const symbols = Object.fromEntries([...fs.readFileSync(labels, 'utf8').matchAll(/al C:([0-9a-f]+) \.(\w+)/gi)]
    .map((m) => [m[2], parseInt(m[1], 16)]));
  return { prg: fs.readFileSync(prg), symbols };
}

// keys: what GETIN returns, in turn; out: the results block the TR writes, as words after
// [mode, cycles a line] (FTRaceOut: lines, frames, slips, late, BA cycles, writes, nS); status: what the TR reports
function run({ prg, symbols }, keys, { out = [312, 500, 0, 0, 0, 19654, 1015], cpl = 63, status = 2 } = {}) {
  const ram = new Uint8Array(0x10000);
  ram.set(prg.subarray(2), prg[0] | prg[1] << 8);
  ram.fill(0x55, RESULTS, RESULTS + 16);   // left over from before
  const ft = new Uint8Array(16);
  ft[0x0f] = 0x46;
  const vic = { 0x11: 0x1b, 0x15: 0x07, 0x20: 0x0e, 0x21: 0x06 };
  const runs = [];
  const pending = [...keys];
  let output = '';

  const cpu = new Mos6502({
    read(a) {
      if (a >= 0xd000 && a < 0xd040) return vic[a & 0x3f] ?? 0;
      if (a >= 0xdef0 && a <= 0xdeff) return ft[a - 0xdef0];
      return ram[a];
    },
    write(a, v) {
      if (a >= 0xd000 && a < 0xd040) { vic[a & 0x3f] = v; return; }
      if (a === 0xdef0) {
        runs.push({ routine: ft[1], command: v, blanked: !(vic[0x11] & 0x10), sprites: vic[0x15],
          cleared: [...ram.subarray(RESULTS, RESULTS + 16)].every((b) => b === 0) });
        ram[RESULTS] = ft[1] - 11;
        ram[RESULTS + 1] = cpl;
        out.forEach((w, i) => { ram[RESULTS + 2 + 2 * i] = w & 0xff; ram[RESULTS + 3 + 2 * i] = w >> 8; });
        vic[0x20] = 0x0f;   // the run leaves the last color written
        vic[0x21] = 0x0f;
        ft[0] = status;
        return;
      }
      if (a > 0xdef0 && a <= 0xdeff) { ft[a - 0xdef0] = v; return; }
      ram[a] = v;
    },
  });
  const ret = (a) => {
    cpu.a = a;
    cpu.p = (cpu.p & ~(FLAG.C | FLAG.Z | FLAG.N)) | (a ? 0 : FLAG.Z) | (a & FLAG.N);
    cpu.pc = (cpu.pull16() + 1) & 0xffff;
  };
  cpu.s = 0xff;
  cpu.pc = symbols.SysAddress;
  cpu.push16(RETURN_TO - 1);
  for (let i = 0; i < 2_000_000 && cpu.pc !== RETURN_TO; i++) {
    if (cpu.pc === CHROUT) { output += String.fromCharCode(cpu.a); ret(cpu.a); continue; }
    if (cpu.pc === LINPRT) { output += String(cpu.a << 8 | cpu.x); ret(0); continue; }
    if (cpu.pc === GETIN) {
      assert.ok(pending.length, `GETIN past the keys:\n${output}`);
      ret(pending.shift());
      continue;
    }
    cpu.step();
  }
  assert.equal(cpu.pc, RETURN_TO, 'the program did not finish');
  return { runs, vic, output: output.replace(/\r/g, '\n') };
}

const key = (c) => c.charCodeAt(0);
const QUIT = 0x51;

test('DMARaceTest runs each mode on the screen it needs and puts the VIC back', { skip }, () => {
  const r = run(build(), [key('1'), key(' '), key('2'), key(' '), key('3'), key(' '), key('4'), key(' '), QUIT]);
  assert.deepEqual(r.runs, [
    { routine: 11, command: 3, blanked: true, sprites: 0, cleared: true },
    { routine: 12, command: 3, blanked: false, sprites: 0, cleared: true },
    { routine: 13, command: 3, blanked: true, sprites: 0, cleared: true },
    { routine: 14, command: 3, blanked: false, sprites: 0, cleared: true },
  ]);
  assert.deepEqual([r.vic[0x11], r.vic[0x15], r.vic[0x20], r.vic[0x21]], [0x1b, 0x07, 0x0e, 0x06]);
  assert.match(r.output, /mode: border checker\n/i);
});

test('DMARaceTest prints what the TR counted', { skip }, () => {
  const r = run(build(), [key('2'), key(' '), QUIT], { out: [263, 600, 1, 2, 1075, 16018, 978], cpl: 65 });
  assert.match(r.output, /mode: background bars\nlines x cycles: +263 x 65\nframes: +600\nsync slips: +1\n/i);
  assert.match(r.output, /late cycles: +2\nwrites a frame: +16018\nba cycles\/frame: +1075\nns a bus cycle: +978\n/i);
});

test('DMARaceTest ignores keys that are not on the menu', { skip }, () => {
  const r = run(build(), [key('0'), key('5'), key('a'), key('4'), key(' '), QUIT]);
  assert.deepEqual(r.runs.map((x) => x.routine), [14]);
});

test('DMARaceTest says when the TR found no raster to sync to, with the cycles it counted', { skip }, () => {
  const r = run(build(), [key('1'), key(' '), QUIT], { status: 8, out: [12345] });
  assert.match(r.output, /no raster sync: 12345 cycles a frame/i);
  assert.doesNotMatch(r.output, /frames:/i);
});

test('DMARaceTest reports another status, then what was counted', { skip }, () => {
  const r = run(build(), [key('4'), key(' '), QUIT], { status: 6 });
  assert.match(r.output, /tr status 6\nlines x cycles:/i);
});

test('DMARaceTest stops at once without the Debug Special IO', { skip }, () => {
  const { prg, symbols } = build();
  const ram = new Uint8Array(0x10000);
  ram.set(prg.subarray(2), prg[0] | prg[1] << 8);
  let output = '';
  const cpu = new Mos6502({ read: (a) => (a >= 0xdef0 && a <= 0xdeff ? 0xff : ram[a]), write: (a, v) => { ram[a] = v; } });
  cpu.s = 0xff;
  cpu.pc = symbols.SysAddress;
  cpu.push16(RETURN_TO - 1);
  for (let i = 0; i < 100_000 && cpu.pc !== RETURN_TO; i++) {
    if (cpu.pc === CHROUT) { output += String.fromCharCode(cpu.a); cpu.pc = (cpu.pull16() + 1) & 0xffff; continue; }
    assert.notEqual(cpu.pc, GETIN, 'it waited for a key');
    cpu.step();
  }
  assert.equal(cpu.pc, RETURN_TO);
  assert.match(output, /set the special io to debug/i);
});
