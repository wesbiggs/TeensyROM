// SPDX-License-Identifier: MIT
// The bus stream (BusStream.h): every C64 cycle is either in a packet or counted as missing.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

const built = new Map();
function harness(name) {
  if (built.has(name)) return built.get(name);
  const out = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'bus-stream-')), 'harness');
  const cc = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', out, path.join(import.meta.dirname, name)], { encoding: 'utf8' });
  assert.equal(cc.status, 0, cc.stderr);
  built.set(name, out);
  return out;
}

function runOn(name, lines) {
  const ran = spawnSync(harness(name), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}
const run = (...lines) => runOn('bus_stream_harness.cpp', lines);
const runUsb = (...lines) => runOn('bus_stream_usb_harness.cpp', lines);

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

test('an REU transfer is a DMA gap after the write that started it, not before', { skip }, () => {
  assert.deepEqual(run('slots 4', 'run 3', 'miss 2', 'reu 65536', 'run 2', 'miss 1', 'run 1', 'entries'),
    ['0 @0 c3 g2:0 c1 g65536:1 c2 g1:0 c1']);
});

test('a second entry in one cycle is not another cycle', { skip }, () => {
  assert.deepEqual(run('slots 4', 'run 10', 'again', 'run 10', 'entries'), ['0 @0 c20']);
});

test('a full ring drops cycles, counts them, and goes on at the right number', { skip }, () => {
  assert.deepEqual(run('slots 2', 'run 1108', 'miss 7', 'run 10', 'state', 'send 1', 'run 3', 'entries', 'state'),
    ['cycles 1125 dropped 117 packets 2', '1 @504 c504', '2 @1125 c3', 'cycles 1128 dropped 117 packets 2']);
});

test('the stream stops once the host has not read for 3 seconds, and not before', { skip }, () => {
  const wait = (n) => Array(n).fill('pass 10000');
  assert.deepEqual(runUsb('cmd 1 0', 'pass 100', 'host 0', ...wait(299), 'state', ...wait(3), 'state', 'cmd 0 0'),
    ['64cc', 'on sent 4 read 340', 'off sent 4 read 340', '45535342', '0', '0', '4']);
});

test('the 3 seconds start again when the host has read', { skip }, () => {
  const wait = Array(200).fill('pass 10000');
  assert.deepEqual(runUsb('cmd 1 0', 'host 0', ...wait, 'host 1', 'pass 100', 'host 0', ...wait, 'state'), ['64cc', 'on sent 4 read 340']);
});

test('a command that took seconds, its reply still in USB, does not stop the stream', { skip }, () => {
  assert.deepEqual(runUsb('cmd 1 0', 'pass 100', 'host 0', 'pass 4000000', 'pass 100', 'state', 'host 1', 'pass 100', 'state'),
    ['64cc', 'on sent 4 read 340', 'on sent 8 read 340']);
});

test('a command keeps sending, and a host that reads nothing during it does not stop the stream', { skip }, () => {
  assert.deepEqual(runUsb('cmd 1 0', 'keep 100', 'state', 'host 0', ...Array(400).fill('keep 10000'), 'state', 'host 1', 'pass 100', 'state'),
    ['64cc', 'on sent 4 read 340', 'on sent 4 read 340', 'on sent 8 read 340']);
});

test('a read time that would keep loop() from running again is refused', { skip }, () => {
  assert.deepEqual(runUsb('cmd 1 21505', 'state', 'cmd 1 500', 'state'),
    ['9b7f', 'Read time must be 0 to 500 nS', 'off sent 0 read 340', '64cc', 'on sent 0 read 500']);
});
