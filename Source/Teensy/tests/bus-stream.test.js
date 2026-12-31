// SPDX-License-Identifier: MIT
// The bus stream (BusStream.h): every C64 cycle is either in a packet or counted as missing.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'bus_stream_harness.cpp');
const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  harnessPath = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'bus-stream-')), 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(...lines) {
  const ran = spawnSync(harness(), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}

test('an entry goes out as flags, data, address low, address high', { skip }, () => {
  assert.deepEqual(run('slots 4', 'run 6', 'last'), ['03 05 34 12']);
});

test('packets hold 504 cycles each, numbered across the cycle counter\'s wrap', { skip }, () => {
  assert.deepEqual(run('slots 8', 'run 1200', 'entries', 'state'),
    ['0 @0 c504', '1 @504 c504', '2 @1008 c192', 'cycles 1200 dropped 0 packets 2']);
});

test('no cycle is gained or lost over a minute of jittered entries', { skip }, () => {
  // 16 packets at a time, so the ring never fills
  const chunk = ['run 8064', 'send 16'];
  assert.deepEqual(run('slots 64', ...Array(7600).fill(chunk).flat(), 'state'), ['cycles 61286400 dropped 0 packets 121600']);
});

test('missed cycles are counted where they are missing, with the reason', { skip }, () => {
  assert.deepEqual(run('slots 4', 'run 10', 'miss 1', 'run 5', 'miss 3000', 'run 5', 'skip 1 40', 'run 5', 'skip 2 1', 'run 1', 'entries', 'state'),
    ['0 @0 c10 g1:0 c5 g3000:0 c5 g40:1 c5 g1:2 c1', 'cycles 3068 dropped 0 packets 0']);
});

test('a second entry in one cycle is not another cycle', { skip }, () => {
  assert.deepEqual(run('slots 4', 'run 10', 'again', 'run 10', 'entries'), ['0 @0 c20']);
});

test('a full ring drops cycles, counts them, and goes on at the right number', { skip }, () => {
  assert.deepEqual(run('slots 2', 'run 1108', 'miss 7', 'run 10', 'state', 'send 1', 'run 3', 'entries', 'state'),
    ['cycles 1125 dropped 117 packets 2', '1 @504 c504', '2 @1125 c3', 'cycles 1128 dropped 117 packets 2']);
});
