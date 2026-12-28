// SPDX-License-Identifier: MIT
// spirorotate3reu.asm on emu_teensycpu.c's TeensyCPU, with and without the REU TeensyCPU.h answers at
// $DF00: each pass stashes the frames of one loop and plays them back by REU transfer.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../lib/toolchain.mjs';
import { findRoms } from '../emu-model.mjs';

const roms = findRoms();
const skip = (!commandExists('cc') && 'cc is not on PATH') || (!commandExists('acme') && 'acme is not on PATH')
  || (!roms && 'no C64 ROMs (install VICE with its ROMs, or set C64_BASIC_ROM, C64_KERNAL_ROM and C64_CHARGEN_ROM)');

let files;
function setup() {
  if (files) return files;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'spirorotate3reu-'));
  const exe = path.join(dir, 'emu_teensycpu');
  const built = spawnSync('cc', ['-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-o', exe, path.join(import.meta.dirname, '..', 'emu_teensycpu.c')],
    { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const romArgs = ['basic', 'kernal', 'chargen'].map((name) => {
    const file = path.join(dir, `${name}.bin`);
    fs.writeFileSync(file, roms[name]);
    return file;
  });
  files = { dir, exe, romArgs };
  return files;
}

// The test build at SPEED degrees a frame, a pass's playback a second
function assemble(speed) {
  const { dir } = setup();
  const prg = path.join(dir, `sr3reu-${speed}.prg`);
  const built = spawnSync('acme', ['-f', 'cbm', '-DTEST=1', '-DSECONDS=1', `-DSPEED=${speed}`, '-o', prg, 'spirorotate3reu.asm'],
    { cwd: import.meta.dirname, encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return prg;
}

function run(prg, ...options) {
  const { exe, romArgs } = setup();
  const ran = spawnSync(exe, [...romArgs, prg, '--speed', '100', ...options], { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return JSON.parse(ran.stdout);
}

// $0340: built frames (2), build jiffies (3), played frames (2), play jiffies (3), loop frames (2), the designs'
// common points, REU banks (2), loop cut short, the points every design had to share a multiple of, bytes set
// outside the stored columns
function figures(r) {
  const w = (i) => r[i] | r[i + 1] << 8;
  return { built: w(0), played: w(5), loop: w(10), common: r[12], banks: w(13), full: r[15], sym: r[16], outside: r[17] };
}

test('two passes build one loop each into a 512K REU and play it back', { skip }, () => {
  const ran = run(assemble(9), '--reu', '512');
  assert.equal(ran.end, 'done', ran.screen.join('\n'));
  const f = figures(ran.results);
  assert.equal(f.banks, 8);
  assert.equal(f.full, 0);
  assert.equal(f.sym, 1, '40 frames fit without asking the designs to share points');
  assert.equal((f.loop * 9 * f.common) % 360, 0, 'the loop turns a whole number of the picture\'s periods');
  assert.equal(f.built, 2 * f.loop, 'each pass built its loop once');
  assert.ok(f.played > 0);
  assert.equal(f.outside, 0, 'no design reaches a column the frames leave out');
  // each frame is 25 transfers of 256 bytes, a stash in the build and a fetch in the playback; the size probe writes a
  // byte to each of 256 banks and reads them back until one is wrong, the ninth
  assert.equal(ran.reuTransfers, 25 * (f.built + f.played) + 256 + f.banks + 1);
});

test('a 128K REU at a degree a frame picks designs that repeat within the 20 frames it holds', { skip }, () => {
  const ran = run(assemble(1), '--reu', '128');
  assert.equal(ran.end, 'done', ran.screen.join('\n'));
  const f = figures(ran.results);
  assert.equal(f.banks, 2);
  assert.equal(f.full, 0);
  assert.ok(f.loop <= 20);
  assert.equal(f.common % f.sym, 0);
  assert.equal((f.loop * f.common) % 360, 0);
});

test('with no REU the program says so and returns to BASIC', { skip }, () => {
  const ran = run(assemble(9));
  assert.equal(ran.end, 'ready');
  assert.deepEqual(ran.screen.slice(-2), ['NO REU FOUND', 'READY.']);
  assert.equal(ran.reuTransfers, 0);
});
