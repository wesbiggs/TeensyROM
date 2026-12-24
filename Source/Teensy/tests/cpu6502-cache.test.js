// SPDX-License-Identifier: MIT
// Cpu6502.h's run cache against its plain loop: the same random programs, built with
// CPU6502_RUN_CACHE and without, must leave the same CPU after every run and the same memory.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'cpu6502_cache_harness.c');
const PROGRAMS = 400;

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('cc') && !inCi && 'cc is not on PATH';

function build(dir, name, defines) {
  const exe = path.join(dir, name);
  const built = spawnSync('cc', ['-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', ...defines, '-o', exe, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return exe;
}

function run(exe) {
  const ran = spawnSync(exe, ['1', String(PROGRAMS)], { encoding: 'utf8', maxBuffer: 1 << 28 });
  assert.equal(ran.status, 0, ran.stderr);
  return ran;
}

test('the run cache leaves every run as the plain loop does: registers, cycles, instructions and memory', { skip }, () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'cpu6502-cache-'));
  const plain = run(build(dir, 'plain', [])).stdout.split('\n');
  const cached = run(build(dir, 'cached', ['-DCPU6502_RUN_CACHE']));
  const lines = cached.stdout.split('\n');
  assert.equal(lines.length, plain.length);
  for (let i = 0; i < plain.length; i++) {
    // "SEED STOP PC A X Y S P CYCLES INSTRUCTIONS", or "SEED ram CHECKSUM"
    if (lines[i] !== plain[i]) assert.fail(`line ${i + 1}: plain ${plain[i]}, cached ${lines[i]}`);
  }

  // and the programs reached what the cache has to get right
  let ran = 0;
  let rewrites = 0;
  for (const stat of cached.stderr.trim().split('\n')) {
    const [, , r, , , , w] = stat.split(' ');
    ran += Number(r);
    rewrites += Number(w);
  }
  const instructions = plain.filter((l) => l && !l.includes(' ram ')).reduce((n, l, i, all) => {
    const [seed, , , , , , , , , ins] = l.split(' ');
    const next = all[i + 1];
    return next && next.split(' ')[0] === seed ? n : n + Number(ins);
  }, 0);
  assert.ok(ran > instructions / 2, `${ran} of ${instructions} instructions ran from blocks`);
  assert.ok(rewrites > 20, `${rewrites} rewrites of decoded code`);
});
