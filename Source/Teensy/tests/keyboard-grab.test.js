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
  assert.equal(ran.status, 0, ran.stdout + ran.stderr);
  assert.doesNotMatch(ran.stdout, /UNSAFE/, 'a transfer took the bus from a running program without waiting for a safe cycle');
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}

const NONE = '0000000000000000';

// cpu prints A X Y S P, the banking registers, $D030, whether the program goes on, the NMIs it took and the
// lowest S.  The program sets S to $F0 and has D and C set.
const REGISTERS = '12 34 56 f0 2b';

test('keys are read by column and row, and CIA 1 comes back as it was', { skip }, () => {
  assert.deepEqual(run('cia 7f ff 00', 'grab', 'scan', 'key 0 7 1', 'key 6 4 1', 'scan', 'end', 'state'),
    ['ok', NONE, '8000000000001000', 'ok', 'running cia 7f ff 00 ram 0 starts 0']);
});

for (const [name, setUp, bank, speed, lowest] of [
  ['a C64 with the KERNAL in', [], '2f f7', 'fc', 'cf'],
  ['a C64 with the KERNAL out', ['port 2f 35'], '2f f5', 'fc', 'cf'],
  ['a C64 with RAM everywhere', ['port 2f 34'], '2f f4', 'fc', 'cf'],
  ['a C64 with the character ROM in', ['port 2f 33'], '2f f3', 'fc', 'cf'],
  ['a C64 whose $01 is all inputs', ['port 00 37'], '00 ff', 'fc', 'cf'],
  ['a C128 in C64 mode at 2 MHz', ['machine c64mode', 'fast'], '2f f7', 'fd', 'cf'],
  ['a C128 in C64 mode with the KERNAL out', ['machine c64mode', 'port 2f 35'], '2f f5', 'fc', 'cf'],
  ['a C128 at 2 MHz', ['machine c128', 'fast'], '00 00', 'fd', 'd1'],
  ['a C128 with its KERNAL out, as in GEOS 128', ['machine c128', 'mmu 7e', 'fast'], '7e 00', 'fd', 'ce'],
  ['the same, if a DMA sees neither the MMU nor the common RAM', ['machine c128', 'mmu 7e', 'fast', 'hidden'], '7e 00', 'fd', 'cf'],
]) {
  test(`${name}: the CPU runs on in a loop, and the program gets everything back`, { skip }, () => {
    const lines = run(...setUp, 'grab', 'state', 'scan', 'end', 'state', 'cpu', 'cia2', 'run 20', 'cpu');
    assert.match(lines[1], /^parked frozen cia 7f ff 00 ram \d+ starts 0$/);
    assert.deepEqual([lines[0], ...lines.slice(2, 6)], ['ok', NONE, 'ok', 'running cia 7f ff 00 ram 0 starts 0',
      `${REGISTERS} bank ${bank} speed ${speed} goes on nmis 0 low ${lowest}`]);
    assert.match(lines[6], / goes on nmis 1 low /, 'the next NMI');
  });
}

test('an NMI of CIA 2\'s that comes due in the loop doesn\'t keep the later ones out', { skip }, () => {
  assert.match(run('grab', 'cia2', 'run 9', 'end', 'cia2', 'run 9', 'cpu').at(-1), /goes on nmis 1 low cf$/);
});

test('CIA 2 coming due at any moment costs a digi player no more than an NMI or two', { skip }, () => {
  // jam: $0318 leads to a crash with the KERNAL out, since the program doesn't have to keep it up
  let parked = 0;
  for (const setUp of [[], ['port 2f 35', 'jam'], ['machine c64mode'], ['machine c128'], ['machine c128 mmu 7e']])
    for (let at = 0; at < 79; at++) {
      const lines = run(...setUp, 'every 41', `run ${200 + at}`, 'grab', 'state', `run ${at}`, 'end', 'every 0', 'run 60', 'cpu', 'cia2', 'run 20', 'cpu', 'state');
      // CIA 2 can keep step with the tries, so that each one finds the handler busy; then the C64 is held
      if (/^parked/.test(lines[1])) parked++;
      const [before, after] = [lines[3], lines[4]].map((line) => line.match(/^12 34 56 f0 2b .* goes on nmis (\d+) low \w+$/)?.[1]);
      assert.equal(Number(after), Number(before) + 1, `${setUp} ${at}: ${lines[3]} / ${lines[4]}`);
      assert.match(lines[5], / ram 0 /);
    }
  assert.ok(parked > 5 * 79 * 0.9, `${parked} of ${5 * 79} parked`);
});

test('a grab that finds an NMI handler busy before its $DD0D read doesn\'t end the program\'s NMIs', { skip }, () => {
  for (let at = 1; at < 20; at++) {
    const [before, after] = run('slow', 'cia2', `run ${at}`, 'every 37', 'grab', 'end', 'run 80', 'cpu', 'run 200', 'cpu').slice(2)
      .map((line) => Number(line.match(/ nmis (\d+) /)?.[1]));
    assert.ok(after >= before + 4, `${at}: ${before}, then ${after}`);
  }
});

test('halted between the two bytes of an NMI vector, the CPU still gets to the loop', { skip }, () => {
  for (const setUp of [['halt soft'], ['port 2f 35', 'halt vector'], ['machine c128', 'halt soft'], ['machine c128', 'mmu 7e', 'halt vector'],
    ...Array.from({ length: 256 }, (_, low) => `soft ${(0x1800 + low).toString(16)}`)
      .flatMap((soft) => [[soft, 'halt soft'], ['machine c128', soft, 'halt soft']])]) {
    const lines = run(...setUp, 'grab', 'state', 'scan', 'end', 'state', 'cpu');
    assert.match(lines[1], /^parked/, setUp.join(' '));
    assert.match(lines[4], / ram 0 starts 0$/, setUp.join(' '));
    assert.match(lines[5], /^12 34 56 f0 2b .* goes on nmis 0 low \w+$/, setUp.join(' '));
  }
});

test('code and data of the program\'s in IO2 are left alone on the way in and out', { skip }, () => {
  const lines = run('ezflash', 'run 50', 'grab', 'state', 'scan', 'end', 'run 50', 'cpu', 'state');
  assert.match(lines[1], /^parked/);
  assert.match(lines[4], /^12 34 56 f0 2b .* goes on nmis 0 low cf$/);
  assert.match(lines[5], / ram 0 /);
});

test('an REU transfer right after /NMI went down doesn\'t make the grab give up on the CPU', { skip }, () => {
  assert.match(run('reu 65', 'grab', 'end', 'cpu').at(-1), /goes on nmis 0 low cf$/, 'an NMI the program did not ask for');
});

test('a SwiftLink byte that waits before the grab, or comes during it, still gets its NMI', { skip }, () => {
  assert.deepEqual(run('deaf 1', 'swift 1', 'deaf 0', 'run 5', 'grab', 'state'), ['ok', 'held frozen cia 7f ff 00 ram 0 starts 1']);
  assert.match(run('swift 0', 'grab', 'swift 1', 'end', 'run 9', 'cpu').at(-1), /goes on nmis 1 low cf NMI low$/);
});

test('a C64 program that can\'t be brought to the loop is held by /DMA', { skip }, () => {
  for (const setUp of ['deaf 1', 'kernal other', 'flip 700 35'])
    assert.deepEqual(run(setUp, 'grab', 'state', 'scan', 'end', 'state'),
      ['ok', 'held frozen cia 7f ff 00 ram 0 starts 1', NONE, 'ok', 'running cia 7f ff 00 ram 0 starts 1']);
});

test('a C128 is never held by /DMA: its RAM would not last', { skip }, () => {
  for (const setUp of ['machine c128 deaf 1', 'machine c128 mmu 7f', 'machine c64mode deaf 1', 'machine c64mode port 2f 34'])
    assert.deepEqual(run(setUp, 'grab', 'state'), ['The program can\'t be interrupted now', 'running cia 7f ff 00 ram 0 starts 0']);
});

test('port directions other than the KERNAL\'s come back too', { skip }, () => {
  assert.deepEqual(run('cia a5 1f f0', 'grab', 'scan', 'end', 'state').slice(2),
    ['ok', 'running cia a5 1f f0 ram 0 starts 0']);
});

test('a joystick in port 2 costs only the bits it holds low', { skip }, () => {
  assert.deepEqual(run('cia 40 ff 00', 'joy2 11', 'grab', 'end', 'state').at(-1), 'running cia 51 ff 00 ram 0 starts 0');
});

test('a joystick in port 1 is not taken for keys', { skip }, () => {
  assert.deepEqual(run('joy1 12', 'key 7 5 1', 'grab', 'scan'), ['ok', '0000000000000020']);
});

test('held by /DMA, RAM under I/O is never written', { skip }, () => {
  assert.deepEqual(run('deaf 1', 'port 2f 34', 'grab', 'state'),
    ['The program keeps I/O banked out', 'running cia 7f ff 00 ram 0 starts 20']);
  assert.deepEqual(run('deaf 1', 'port 2f 34', 'pause 1', 'grab', 'state'),
    ['Paused with I/O banked out', 'held frozen cia 7f ff 00 ram 0 starts 20']);
});

test('another command\'s DMA leaves the CPU parked', { skip }, () => {
  assert.match(run('grab', 'peek', 'state')[1], /^parked frozen .* starts 0$/);
  assert.deepEqual(run('grab', 'peek', 'scan', 'end', 'state').slice(1), [NONE, 'ok', 'running cia 7f ff 00 ram 0 starts 0']);
  assert.deepEqual(run('deaf 1', 'grab', 'peek', 'state').slice(1), ['held frozen cia 7f ff 00 ram 0 starts 1']);
});

test('a host that is gone lets the C64 go, with CIA 1 restored', { skip }, () => {
  const lines = run('grab', 'wait 2990', 'state', 'wait 20', 'state', 'scan');
  assert.match(lines[1], /^parked frozen/);
  assert.deepEqual(lines.slice(2), ['running cia 7f ff 00 ram 0 starts 0', 'failed']);
});

test('a pause outlives a grab, and can begin or end during one', { skip }, () => {
  assert.match(run('pause 1', 'grab', 'state').at(-1), /^parked frozen .* starts 0$/);
  assert.equal(run('pause 1', 'grab', 'end', 'state').at(-1), 'held frozen cia 7f ff 00 ram 0 starts 1');
  assert.equal(run('pause 1', 'grab', 'pause 0', 'scan', 'end', 'state').at(-1), 'running cia 7f ff 00 ram 0 starts 0');
  assert.equal(run('grab', 'pause 1', 'scan', 'end', 'state').at(-1), 'held frozen cia 7f ff 00 ram 0 starts 1');
});

test('no grab while something else has the bus, or without PHI2', { skip }, () => {
  assert.deepEqual(run('busy 1', 'grab'), ['The C64 bus is in use']);
  assert.deepEqual(run('dead 1', 'grab', 'state'), ['C64 bus not clocking, or DMA timed out', 'running cia 7f ff 00 ram 0 starts 0']);
});

test('PHI2 stopping during a grab is reported', { skip }, () => {
  assert.deepEqual(run('grab', 'dead 1', 'scan', 'end'), ['ok', 'failed', 'failed']);
});

test('after a reset the keyboard can be had again', { skip }, () => {
  assert.deepEqual(run('grab', 'reset', 'state', 'grab', 'scan').slice(2), ['ok', NONE]);
  assert.deepEqual(run('pause 1', 'reset', 'state', 'grab'), ['running cia 00 00 00 ram 0 starts 0', 'ok']);
});

test('a reset ends the grab: the next program gets neither a parked CPU, /NMI down nor the last one\'s CIA 1', { skip }, () => {
  const lines = run('grab', 'reset', 'wait 3001', 'end', 'state', 'cpu');
  assert.match(lines[2], /cia 00 00 00 ram \d+ starts 0$/);
  assert.doesNotMatch(lines[3], /NMI low/);
});

test('every reset lets the C64 go, a directly launched cartridge\'s too', () => {
  // HandleExecution sets doReset itself, so SetUpMainMenuROM alone would miss an autolaunch button's CRT.
  assert.match(SKETCH, /\bif \(doReset\)\s*\{(?:(?!\bdelay\b)[^])*?\bSetResetAssert;\s*ReleaseC64ForReset\(\);/);
  assert.match(SKETCH, /^FLASHMEM void SetUpMainMenuROM\(\)(?:(?!^\})[^])*?\bReleaseC64ForReset\(\);\s*doReset = true;/m);
});
