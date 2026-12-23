// SPDX-License-Identifier: MIT
// The USB Light Pen's pointer sprite (LightPenPointer.h): it takes a sprite the program has off,
// draws from the tape buffer in VIC bank 0 only, and gives way when the program takes the sprite.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'light_pen_pointer_harness.cpp');
const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'light-pen-pointer-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(lines) {
  const ran = spawnSync(harness(), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}
const sprites = (out) => out.filter((l) => l.startsWith('sprite')).map((l) => l.split(' ')[1]);

test('the pointer takes the last sprite the program has off, with its shape in the tape buffer', { skip }, () => {
  const out = run(['poke d015 03', 'want 1 300 120', 'update', 'peek 07ff', 'peek d00e', 'peek d00f', 'peek d010', 'peek d015', 'peek 0340', 'peek d02e']);
  assert.deepEqual(sprites(out), ['07']);
  // shape pointer 13 ($0340), X 300 (low byte $2c, bit 7 of $D010), Y 120, enabled beside the program's two
  assert.deepEqual(out.slice(2), ['0d', '2c', '78', '80', '83', '80', '01']);
  // with 7 in use it takes 6; with all eight in use, none
  assert.deepEqual(sprites(run(['poke d015 80', 'want 1 100 100', 'update'])), ['06']);
  assert.deepEqual(sprites(run(['poke d015 ff', 'want 1 100 100', 'update', 'peek 0340'])), ['ff']);
});

test('it moves with the aim, rewriting little, and follows the screen', { skip }, () => {
  const out = run(['want 1 100 100', 'update', 'want 1 101 102', 'update', 'peek d00e', 'peek d00f', 'poke d018 25', 'update', 'peek 0bff']);
  const writes = out.filter((l) => l.startsWith('writes')).map((l) => +l.split(' ')[1]);
  assert.ok(writes[1] <= 4, `a move wrote ${writes[1]} bytes`);
  assert.deepEqual(out.filter((l) => !/ /.test(l)), ['65', '66', '0d']);   // X 101, Y 102; pointer byte at the new screen's end
});

test('only in VIC bank 0: in another bank it stays off, and one shown goes off', { skip }, () => {
  assert.deepEqual(sprites(run(['poke dd00 96', 'want 1 100 100', 'update', 'peek 0340'])), ['ff']);
  const out = run(['want 1 100 100', 'update', 'poke dd00 94', 'update', 'peek d015']);
  assert.deepEqual(sprites(out), ['07', 'ff']);
  assert.equal(out[out.length - 1], '00');
});

test('a program that takes the sprite keeps it, and the pointer moves to another', { skip }, () => {
  // the program puts its own sprite 7 somewhere else and switches it on
  const out = run(['want 1 100 100', 'update', 'poke d00e 20', 'poke 07ff 40', 'update', 'peek d015', 'peek d00e', 'peek 07ff']);
  assert.deepEqual(sprites(out), ['07', '06']);
  assert.deepEqual(out.slice(-3), ['c0', '20', '40']);   // 7 left on as the program set it, 6 the pointer's
});

test('a program that switches the sprite off without taking it gets it back on, and asked off it goes off', { skip }, () => {
  const out = run(['want 1 100 100', 'update', 'poke d015 00', 'update', 'peek d015', 'want 0 100 100', 'update', 'peek d015']);
  assert.deepEqual(sprites(out), ['07', '07', 'ff']);
  assert.deepEqual(out.filter((l) => !/ /.test(l)), ['80', '00']);
});
