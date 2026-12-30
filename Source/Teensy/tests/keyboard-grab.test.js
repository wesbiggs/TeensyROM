// SPDX-License-Identifier: MIT
// The keyboard grab (KeyboardGrab.h): the keys the host gets, and the C64 the program gets back.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { blankComments } from '../../../tools/lib/source-text.mjs';
import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'keyboard_grab_harness.cpp');
const SKETCH = blankComments(fs.readFileSync(path.join(import.meta.dirname, '..', 'Teensy.ino'), 'utf8'));
const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'keyboard-grab-'));
  harnessPath = path.join(dir, 'harness');
  const release = SKETCH.match(/^FLASHMEM void ReleaseC64ForReset\(\)\s*^\{.*?^\}/ms);
  assert.ok(release, 'Teensy.ino has no ReleaseC64ForReset');
  fs.writeFileSync(path.join(dir, 'ReleaseC64ForReset.inc'), release[0] + '\n');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-I', dir, '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(...lines) {
  const ran = spawnSync(harness(), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}

const NONE = '0000000000000000';

test('keys are read by column and row, and CIA 1 comes back as it was', { skip }, () => {
  assert.deepEqual(run('cia 7f ff 00', 'grab', 'scan', 'key 0 7 1', 'key 6 4 1', 'scan', 'end', 'state'),
    ['ok', NONE, '8000000000001000', 'ok', 'running cia 7f ff 00 ram 0 starts 1']);
});

test('port directions other than the KERNAL\'s come back too', { skip }, () => {
  assert.deepEqual(run('cia a5 1f f0', 'grab', 'scan', 'end', 'state').slice(2),
    ['ok', 'running cia a5 1f f0 ram 0 starts 1']);
});

test('a joystick in port 2 costs only the bits it holds low', { skip }, () => {
  assert.deepEqual(run('cia 40 ff 00', 'joy2 11', 'grab', 'end', 'state').at(-1), 'running cia 51 ff 00 ram 0 starts 1');
});

test('a joystick in port 1 is not taken for keys', { skip }, () => {
  assert.deepEqual(run('joy1 12', 'key 7 5 1', 'grab', 'scan'), ['ok', '0000000000000020']);
});

test('RAM under I/O is never written: wait for I/O, or give up', { skip }, () => {
  assert.deepEqual(run('io 3', 'grab', 'end', 'state'), ['ok', 'ok', 'running cia 7f ff 00 ram 0 starts 4']);
  assert.deepEqual(run('io -1', 'grab', 'state'),
    ['The program keeps I/O banked out', 'running cia 7f ff 00 ram 0 starts 20']);
});

test('another command\'s DMA leaves the C64 parked', { skip }, () => {
  assert.deepEqual(run('grab', 'peek', 'state', 'scan', 'end'),
    ['ok', 'parked frozen cia 7f ff 00 ram 0 starts 1', NONE, 'ok']);
});

test('a host that is gone lets the C64 go, with CIA 1 restored', { skip }, () => {
  assert.deepEqual(run('grab', 'wait 3000', 'state', 'wait 1', 'state', 'scan'),
    ['ok', 'parked frozen cia 7f ff 00 ram 0 starts 1', 'running cia 7f ff 00 ram 0 starts 1', 'failed']);
});

test('a pause outlives a grab, and can begin or end during one', { skip }, () => {
  assert.equal(run('pause 1', 'grab', 'end', 'state').at(-1), 'parked frozen cia 7f ff 00 ram 0 starts 0');
  assert.equal(run('pause 1', 'grab', 'pause 0', 'scan', 'end', 'state').at(-1), 'running cia 7f ff 00 ram 0 starts 0');
  assert.equal(run('grab', 'pause 1', 'scan', 'end', 'state').at(-1), 'parked frozen cia 7f ff 00 ram 0 starts 1');
  assert.deepEqual(run('pause 1', 'io -1', 'grab', 'state'),
    ['Paused with I/O banked out', 'parked frozen cia 7f ff 00 ram 0 starts 0']);
});

test('no grab while something else has the bus, or without PHI2', { skip }, () => {
  assert.deepEqual(run('busy 1', 'grab'), ['The C64 bus is in use']);
  assert.deepEqual(run('dead 1', 'grab', 'state'), ['C64 bus not clocking', 'running cia 7f ff 00 ram 0 starts 0']);
});

test('PHI2 stopping during a grab is reported', { skip }, () => {
  assert.deepEqual(run('grab', 'dead 1', 'scan', 'end'), ['ok', 'failed', 'failed']);
});

test('after a reset the keyboard can be had again', { skip }, () => {
  assert.deepEqual(run('grab', 'reset', 'state', 'grab', 'scan'),
    ['ok', 'running cia 00 00 00 ram 0 starts 1', 'ok', NONE]);
  assert.deepEqual(run('pause 1', 'reset', 'state', 'grab'), ['running cia 00 00 00 ram 0 starts 0', 'ok']);
});

test('a reset ends the grab: the next program gets neither a parked C64 nor the last one\'s CIA 1', { skip }, () => {
  assert.deepEqual(run('grab', 'reset', 'wait 3001', 'end', 'state'),
    ['ok', 'ok', 'running cia 00 00 00 ram 0 starts 1']);
});

test('every reset lets the C64 go, a directly launched cartridge\'s too', () => {
  // HandleExecution sets doReset itself, so SetUpMainMenuROM alone would miss an autolaunch button's CRT.
  assert.match(SKETCH, /\bif \(doReset\)\s*\{(?:(?!\bdelay\b)[^])*?\bSetResetAssert;\s*ReleaseC64ForReset\(\);/);
  assert.match(SKETCH, /^FLASHMEM void SetUpMainMenuROM\(\)(?:(?!^\})[^])*?\bReleaseC64ForReset\(\);\s*doReset = true;/m);
});
