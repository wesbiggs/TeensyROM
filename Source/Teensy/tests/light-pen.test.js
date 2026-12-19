// SPDX-License-Identifier: MIT
// IOH_LightPen's bus job (LightPenJob.h) on a simulated C64 bus, frame after frame: it has to
// make the VIC-II latch where it aims, once a frame, without leaving CIA1's port changed.
// The simulated VIC follows what VICE x64sc measures for a CIA1 write after the $D012 change.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'light_pen_harness.cpp');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'light-pen-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

// frames: [{ frame, x, y, aimX, aimY } | { frame, none: true }], plus the summary values
function run(args) {
  const ran = spawnSync(harness(), args.map(String), { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  const frames = [];
  const summary = {};
  for (const line of ran.stdout.split(/\r?\n/).filter(Boolean)) {
    const f = line.match(/^frame (\d+) (?:latch (\d+) (\d+) aim (\d+) (\d+)|none)$/);
    if (f) {
      frames.push(f[2] === undefined ? { frame: +f[1], none: true }
        : { frame: +f[1], x: +f[2], y: +f[3], aimX: +f[4], aimY: +f[5] });
      continue;
    }
    const [key, ...rest] = line.split(' ');
    summary[key] = rest;
  }
  return { frames, summary };
}

// the first frame may end before the first job has reached the pen's line
const afterFirst = (frames) => frames.slice(1);

test('aims land on the latch table VICE x64sc measures on a 6569', { skip }, () => {
  // a CIA1 write 12 and 50 cycles after $D012 changes latched $02 and $9A; 4 units a cycle between
  for (const x of [2, 6, 0x9a]) assert.deepEqual(run(['pal', x, 150, 1]).summary.aim, [String(x), '150']);
  // between two cycles it takes the nearer, rounding up
  assert.deepEqual(run(['pal', 100, 150, 1]).summary.aim, ['102', '150']);
  // past the right end the aim stops at the last cycle it allows, 3 from the end of the line
  assert.deepEqual(run(['pal', 0xee, 150, 1]).summary.aim, [String(4 * 60 - 46), '150']);
  // pen X runs unwrapped: the left border's edge, before X wraps to 0, is negative, and latches W - 6
  assert.deepEqual(run(['pal', -6, 150, 1]).summary.aim, [String(252 - 6), '150']);
  assert.deepEqual(run(['ntsc', -6, 150, 1]).summary.aim, [String(256 - 6), '150']);
  for (const f of afterFirst(run(['pal', -6, 150, 10]).frames)) assert.deepEqual([f.x, f.y], [246, 150]);
});

for (const standard of ['pal', 'ntsc']) {
  test(`${standard}: with the pen held still every frame latches where it aims, and CIA1's port is put back`, { skip }, () => {
    for (const [x, line] of [[100, 150], [14, 60], [170, 200], [50, 2]]) {
      for (const seed of [1, 2, 3]) {
        const { frames, summary } = run([standard, x, line, 40, 'seed', seed]);
        for (const f of afterFirst(frames)) {
          assert.ok(!f.none, `frame ${f.frame} latched nothing (x ${x} line ${line} seed ${seed})`);
          assert.deepEqual([f.x, f.y], [f.aimX, f.aimY], `frame ${f.frame}`);
        }
        assert.deepEqual(summary.ddrb, ['00', 'prb', '00']);
        assert.deepEqual(summary.nosync, ['0']);
        assert.ok(+summary.maxhold[0] <= 100, `held the bus ${summary.maxhold[0]} cycles`);
      }
    }
  });
}

test('on a bad line the strike moves one line down, at the same X', { skip }, () => {
  // yscroll 3: line 131 ($83) is a bad line, and the VIC holds the bus across the visible part of it
  const { frames, summary } = run(['pal', 60, 131, 30, 'den', 'yscroll', 3]);
  for (const f of afterFirst(frames)) assert.deepEqual([f.x, f.y], [f.aimX, f.aimY + 1], `frame ${f.frame}`);
  assert.ok(+summary.maxhold[0] <= 150, `held the bus ${summary.maxhold[0]} cycles`);
  // a line that is not a bad line is struck where aimed, screen on or not
  for (const f of afterFirst(run(['pal', 60, 132, 30, 'den', 'yscroll', 3]).frames)) {
    assert.deepEqual([f.x, f.y], [f.aimX, f.aimY]);
  }
});

test('lines from 256 latch their low 8 bits, as $D014 has no ninth', { skip }, () => {
  for (const f of afterFirst(run(['pal', 30, 280, 20]).frames)) assert.deepEqual([f.x, f.y], [30, 280 - 256]);
});

test('a program driving port B (DDRB not $00) is left alone: no strike and no write', { skip }, () => {
  const { frames, summary } = run(['pal', 30, 100, 10, 'ddrb', 0xff]);
  assert.ok(frames.every((f) => f.none));
  assert.deepEqual(summary.struck, ['0']);
  assert.deepEqual(summary.ddrb, ['ff', 'prb', '5a']);
});

test('a pen that moves every frame still latches where it aimed whenever it latches', { skip }, () => {
  for (const standard of ['pal', 'ntsc']) {
    const { frames } = run([standard, 0, 0, 300, 'move', 'den', 'seed', 7]);
    const latched = frames.filter((f) => !f.none);
    assert.ok(latched.length > frames.length * 0.8, `${standard}: only ${latched.length} of ${frames.length} frames latched`);
    for (const f of latched) {
      // a bad line moves it one line down, and can hold the strike one cycle (4 units) late
      assert.ok(f.y === f.aimY || f.y === (f.aimY + 1) % 256, `${standard} frame ${f.frame} y ${f.y} aimed ${f.aimY}`);
      assert.ok(f.x === f.aimX || (f.x === f.aimX + 4 && f.y === f.aimY), `${standard} frame ${f.frame} x ${f.x} aimed ${f.aimX}`);
    }
  }
});

test('dithering: the latch alternates either side of the aim, so averaging reads gets it to 2 pixels', { skip }, () => {
  for (const standard of ['pal', 'ntsc']) {
    for (const x of [100, 101, 102, 103, 50, 51]) {
      const { frames, summary } = run([standard, x, 150, 41, 'dither', 'seed', 4]);
      assert.deepEqual(summary.aim, [String(x), '150'], 'the register reports the aim itself');
      const xs = afterFirst(frames).map((f) => {
        assert.ok(!f.none, `${standard} x ${x}: frame ${f.frame} latched nothing`);
        assert.equal(f.y, 150);
        return f.x;
      });
      for (const v of xs) assert.ok(Math.abs(v - x) < 4, `${standard} x ${x}: latched ${v}, a strike step away at most`);
      const mean = (a) => a.reduce((t, v) => t + v, 0) / a.length;
      // any 8 reads in a row average to the aim exactly; any 5 within 8/5 pixels (0.8 units)
      for (let i = 0; i + 8 <= xs.length; i++) assert.equal(mean(xs.slice(i, i + 8)), x, `${standard} x ${x} at ${i}`);
      for (let i = 0; i + 5 <= xs.length; i++) assert.ok(Math.abs(mean(xs.slice(i, i + 5)) - x) <= 0.8, `${standard} x ${x} at ${i}`);
    }
  }
});

test('with dithering off an aim between strike steps latches the nearer step every frame', { skip }, () => {
  for (const f of afterFirst(run(['pal', 101, 150, 20]).frames)) assert.equal(f.x, 102);
});
