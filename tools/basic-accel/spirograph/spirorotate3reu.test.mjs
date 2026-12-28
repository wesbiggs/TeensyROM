// SPDX-License-Identifier: MIT
// spirorotate3reu.asm on emu_teensycpu.c's TeensyCPU, with and without the REU TeensyCPU.h answers at
// $DF00: each pass stashes the frames of one loop and plays them back by REU transfer, while the next pass's frames
// are drawn and stashed between the played ones.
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

// The test build at SPEED degrees a frame, a pass's playback a second, checking each played frame against the
// checksum it was stored with
function assemble(speed) {
  const { dir } = setup();
  const prg = path.join(dir, `sr3reu-${speed}.prg`);
  const built = spawnSync('acme', ['-f', 'cbm', '-DTEST=1', '-DVERIFY=1', '-DSECONDS=1', `-DSPEED=${speed}`, '-o', prg, 'spirorotate3reu.asm'],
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

// $0340: built frames (2), build jiffies (3), played frames (2), play jiffies (3), the last pass's loop frames (2), its
// designs' common points, REU banks (2), loop cut short, the points every design had to share a multiple of, bytes set
// outside the stored columns; $0352: frames stored while a pass played (2), waits for REU room (2), frame slots (2),
// played frames whose checksum differed from the stored frame's (2), played frames checked (2)
function figures(r) {
  const w = (i) => r[i] | r[i + 1] << 8;
  const t = (i) => w(i) | r[i + 2] << 16;
  return {
    built: w(0), buildJiffies: t(2), played: w(5), playJiffies: t(7), loop: w(10), common: r[12], banks: w(13), full: r[15],
    sym: r[16], outside: r[17], background: w(18), waits: w(20), slots: w(22), bad: w(24), checked: w(26),
  };
}

// The playback keeps the screen's 50 frames a second while the next pass is drawn, each frame the one stored in its
// slot
function playsAtFullRate(f) {
  assert.ok(f.played > 0);
  assert.ok(f.checked > 0);
  assert.equal(f.bad, 0, 'played frames that differ from the frame stored in their slot');
  assert.ok(f.played / (f.playJiffies / 60) >= 49, `${f.played} frames in ${f.playJiffies} jiffies`);
}

test('a 512K REU stores the next pass while the first plays, at 50 frames a second', { skip }, () => {
  const ran = run(assemble(9), '--reu', '512');
  assert.equal(ran.end, 'done', ran.screen.join('\n'));
  const f = figures(ran.results);
  assert.equal(f.banks, 8);
  assert.equal(f.slots, 81, '(8 * 256 - 1) / 25 frames of 25 pages after page 0');
  assert.equal(f.full, 0);
  assert.equal(f.sym, 1, '40 frames fit without asking the designs to share points');
  assert.equal((f.loop * 9 * f.common) % 360, 0, 'the loop turns a whole number of the picture\'s periods');
  assert.ok(f.background > 0, 'frames stored while a pass played');
  assert.equal(f.waits, 0, 'two loops of at most 40 frames fit in 81 slots');
  playsAtFullRate(f);
  assert.equal(f.outside, 0, 'no design reaches a column the frames leave out');
});

test('a 128K REU at a degree a frame picks designs that repeat within its 20 slots, and waits for room', { skip }, () => {
  const ran = run(assemble(1), '--reu', '128');
  assert.equal(ran.end, 'done', ran.screen.join('\n'));
  const f = figures(ran.results);
  assert.equal(f.banks, 2);
  assert.equal(f.slots, 20);
  assert.equal(f.full, 0);
  assert.ok(f.loop <= 20);
  assert.equal(f.common % f.sym, 0);
  assert.equal((f.loop * f.common) % 360, 0);
  assert.ok(f.waits > 0, 'the next pass waited for the playing pass\'s slots');
  playsAtFullRate(f);
});

test('a 512K REU at a degree a frame goes round its 81 slots', { skip }, () => {
  const ran = run(assemble(1), '--reu', '512');
  assert.equal(ran.end, 'done', ran.screen.join('\n'));
  const f = figures(ran.results);
  assert.equal(f.slots, 81);
  assert.equal(f.sym, 5, '72 frames fit, 90 would not');
  assert.ok(f.built > f.slots, 'the stored frames passed the end of the REU and went on from slot 0');
  playsAtFullRate(f);
  assert.equal(f.outside, 0);
});

test('a 16M REU holds 2621 frames: a 360-frame loop is stored whole while the last plays', { skip }, () => {
  const ran = run(assemble(1), '--reu', '16384');
  assert.equal(ran.end, 'done', ran.screen.join('\n'));
  const f = figures(ran.results);
  assert.equal(f.banks, 256);
  assert.equal(f.slots, 2621, '(65536 - 1) / 25');
  assert.equal(f.waits, 0);
  assert.ok(f.background >= 360, `${f.background} frames stored while a pass played`);
  playsAtFullRate(f);
});

test('with no REU the program says so and returns to BASIC', { skip }, () => {
  const ran = run(assemble(9));
  assert.equal(ran.end, 'ready');
  assert.deepEqual(ran.screen.slice(-2), ['NO REU FOUND', 'READY.']);
  assert.equal(ran.reuTransfers, 0);
});
