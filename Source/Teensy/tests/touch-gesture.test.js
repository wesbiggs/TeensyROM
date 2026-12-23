// SPDX-License-Identifier: MIT
// Touch screen gestures (TouchGesture.h): taps and sideways swipes for the TR menu, and a swipe up
// from the bottom border that takes the TR back to its menu.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'touch_gesture_harness.cpp');
const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'touch-gesture-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

// a stroke on the HAMTYSAN panel (X 0-16383, Y 0-9599): points [x, y] spread over ms
function stroke(points, ms, start = 0) {
  const lines = points.map(([x, y], i) => `touch 1 ${x} ${y} ${start + Math.round((ms * i) / Math.max(1, points.length - 1))}`);
  const [x, y] = points[points.length - 1];
  return [...lines, `touch 0 ${x} ${y} ${start + ms}`];
}

function run(lines) {
  const ran = spawnSync(harness(), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}

test('a short touch that hardly moves is a tap, where it landed', { skip }, () => {
  assert.deepEqual(run(stroke([[5000, 3000], [5100, 3050]], 150)), ['tap 5000 3000']);
  assert.deepEqual(run(stroke([[5000, 3000], [5000, 3000]], 900)), []);          // held too long
  assert.deepEqual(run(stroke([[5000, 3000], [6000, 3000]], 150)), []);          // moved too far for a tap, too little for a swipe
});

test('a quick sideways stroke across a fifth of the panel is a swipe left or right', { skip }, () => {
  assert.deepEqual(run(stroke([[12000, 5000], [9000, 5200], [6000, 5400]], 300)), ['left']);
  assert.deepEqual(run(stroke([[3000, 5000], [9000, 4500]], 300)), ['right']);
  assert.deepEqual(run(stroke([[3000, 3000], [9000, 7000]], 300)), []);          // too steep
  assert.deepEqual(run(stroke([[3000, 5000], [9000, 5000]], 1500)), []);         // too slow
});

test('a stroke up from the bottom border is a swipe up; one from higher, or sideways, is not', { skip }, () => {
  assert.deepEqual(run(stroke([[8000, 9400], [8100, 7000], [8200, 5000]], 400)), ['up']);
  assert.deepEqual(run(stroke([[8000, 7000], [8000, 3000]], 400)), []);          // started above the border
  assert.deepEqual(run(stroke([[8000, 9400], [8000, 8500]], 400)), []);          // didn't rise far enough
  assert.deepEqual(run(stroke([[3000, 9400], [12000, 7000]], 400)), ['right']);  // mostly sideways
});
