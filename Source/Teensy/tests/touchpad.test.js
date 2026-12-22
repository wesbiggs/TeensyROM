// SPDX-License-Identifier: MIT
// A USB touch screen as a trackpad for the TR's USB mouse registers (TouchPad.h): drags move the
// pointer relative to where it is, a tap clicks, and a tap then a touch drags with the button held.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'touchpad_harness.cpp');
const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'touchpad-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

// the HAMTYSAN panel's range
const PANEL = 'panel pal 0 16383 0 9599';

function run(lines) {
  const ran = spawnSync(harness(), { input: [PANEL, ...lines].join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean).map((l) => l.split(' ').slice(1).map(Number));
}

test('a drag moves the pointer by as much as the finger moved, from wherever it starts', { skip }, () => {
  // the panel's width stands for the PAL frame, 408 pixels, at 4 counts a pixel
  const moves = run(['touch 1 0 4800 0', 'touch 1 8192 4800 10', 'touch 1 16383 4800 20', 'touch 0 16383 4800 30']);
  assert.deepEqual(moves[0], [0, 0]);   // touching down doesn't move the pointer
  assert.equal(moves.reduce((sum, [dx]) => sum + dx, 0), 408 * 4);
  // a second touch somewhere else starts from there: no jump
  const again = run(['touch 1 1000 1000 0', 'touch 0 1000 1000 500', 'touch 1 15000 9000 600', 'touch 1 15000 8000 610']);
  assert.deepEqual(again[2], [0, 0]);
  assert.ok(again[3][0] === 0 && again[3][1] < 0);
});

test('a tap is a short left click; a long press or a drag is not', { skip }, () => {
  const tap = run(['touch 1 8000 4000 0', 'buttons 99', 'touch 0 8000 4000 100', 'buttons 120', 'buttons 159', 'buttons 160']);
  assert.deepEqual([tap[1], ...tap.slice(3)].map(([v]) => v), [0, 1, 1, 0]);
  const press = run(['touch 1 8000 4000 0', 'touch 0 8000 4000 400', 'buttons 410']);
  assert.equal(press[2][0], 0);
  const drag = run(['touch 1 8000 4000 0', 'touch 1 9000 4000 50', 'touch 0 9000 4000 100', 'buttons 110']);
  assert.equal(drag[3][0], 0);
});

test('a tap then a touch drags with the button held, and a double tap is two clicks', { skip }, () => {
  const out = run([
    'touch 1 8000 4000 0', 'touch 0 8000 4000 80',       // tap: click 80-140
    'touch 1 8100 4000 150',                              // touch again soon: hold
    'buttons 145', 'buttons 179', 'buttons 180',          // released between the click and the hold
    'touch 1 12000 6000 300', 'buttons 300',              // dragging with the button down
    'touch 0 12000 6000 400', 'buttons 401', 'buttons 470', // let go: no extra click
  ]);
  assert.deepEqual([out[3], out[4], out[5], out[7], out[9], out[10]].map(([b]) => b), [0, 0, 1, 1, 0, 0]);
  assert.ok(out[6][0] > 0 && out[6][1] > 0);
  // a touch long after a tap is a plain touch
  const late = run(['touch 1 8000 4000 0', 'touch 0 8000 4000 80', 'touch 1 8000 4000 1000', 'buttons 1100']);
  assert.equal(late[3][0], 0);
});
