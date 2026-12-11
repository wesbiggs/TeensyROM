// SPDX-License-Identifier: MIT
// Special IO service sets (IO_Handlers/IOServices.h): which TDrive / SwiftLink / REU sets each board can select, the a/A list
// that shows one TDrive entry, the on/off switches of the settings page, and that the IO map matches the handlers' splits.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'io_services_harness.cpp');
const COMMON = path.join(import.meta.dirname, '..', 'MinimalBoot', 'Common');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

const harnesses = {};
function harness(board) {
  if (harnesses[board]) return harnesses[board];
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'io-services-'));
  const out = path.join(dir, 'harness');
  const flags = board === 'tr-plus' ? ['-DTRPLUS'] : [];
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', ...flags, '-o', out, HARNESS_SOURCE],
    { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return (harnesses[board] = out);
}

function run(board, lines) {
  const ran = spawnSync(harness(board), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}

const TDRIVE = 1, SWIFT = 2, REU = 4;

test('TR+: every set of TDrive, SwiftLink and the REU fits the IO map and has a handler', { skip }, () => {
  assert.deepEqual(run('tr-plus', ['sets']), [
    '0 IOH_None fits available',
    '1 IOH_TDrive fits available',
    '2 IOH_Swiftlink fits available',
    '3 IOH_TDriveSwift fits available',
    '4 IOH_REU fits available',
    '5 IOH_TDriveREU fits available',
    '6 IOH_Swiftlink_REU fits available',
    '7 IOH_TDriveSwiftREU fits available',
  ]);
});

// The TR's TDrive is the agent, which answers all of IO1 above $DE07 and the REU's registers at $DF00; SwiftLink fits beside it
// ($DE00-$DE07) but no handler holds the two yet, and the TR has no REU.
test('TR: TDrive (the agent) and SwiftLink each alone; the agent collides with the REU', { skip }, () => {
  assert.deepEqual(run('tr', ['sets']), [
    '0 IOH_None fits available',
    '1 IOH_TDriveAgent fits available',
    '2 IOH_Swiftlink fits available',
    '3 none fits -',
    '4 none fits -',
    '5 none collides -',
    '6 none fits -',
    '7 none collides -',
  ]);
});

test('TR+: the a/A list shows one TDrive entry, not the four sets', { skip }, () => {
  const list = run('tr-plus', ['list']);
  assert.ok(list.includes('IOH_TDrive'));
  assert.ok(list.includes('IOH_TDriveAgent'));
  for (const set of ['IOH_TDriveSwift', 'IOH_TDriveREU', 'IOH_TDriveSwiftREU', 'IOH_Swiftlink_REU']) {
    assert.ok(!list.includes(set), `${set} in the a/A list`);
  }
  assert.equal(list[0], 'IOH_None');
  assert.equal(list.at(-1), 'IOH_TDriveAgent');
});

test('TR+: a/A from a set steps from its first service, and wraps at both ends', { skip }, () => {
  assert.deepEqual(run('tr-plus', [
    'up IOH_TDriveSwiftREU', 'down IOH_TDriveSwiftREU', 'up IOH_Swiftlink_REU', 'down IOH_Swiftlink_REU',
    'up IOH_TDriveAgent', 'down IOH_None', 'up IOH_USBMouse', 'down IOH_TDriveAgent',
  ]), [
    'IOH_TDriveAgent', 'IOH_USBMouse', 'IOH_MIDI_Datel', 'IOH_None',
    'IOH_None', 'IOH_TDriveAgent', 'IOH_TDrive', 'IOH_TDrive',
  ]);
});

test('a value written outright is taken as before (the b key writes IOH_None)', { skip }, () => {
  assert.deepEqual(run('tr-plus', ['step IOH_TDriveSwiftREU IOH_None', 'step IOH_GeoRAM IOH_None']), ['IOH_None', 'IOH_None']);
});

test('TR+: the switches add and remove services one at a time', { skip }, () => {
  assert.deepEqual(run('tr-plus', [
    `toggle IOH_None ${TDRIVE}`, `toggle IOH_TDrive ${SWIFT}`, `toggle IOH_TDriveSwift ${REU}`,
    `toggle IOH_TDriveSwiftREU ${TDRIVE}`, `toggle IOH_Swiftlink_REU ${SWIFT}`, `toggle IOH_REU ${REU}`,
  ]), ['IOH_TDrive', 'IOH_TDriveSwift', 'IOH_TDriveSwiftREU', 'IOH_Swiftlink_REU', 'IOH_REU', 'IOH_None']);
});

test('a switch from a Special IO that is not a service set replaces it', { skip }, () => {
  assert.deepEqual(run('tr-plus', [`toggle IOH_GeoRAM ${SWIFT}`, `toggle IOH_TDriveAgent ${REU}`]),
    ['IOH_Swiftlink', 'IOH_REU']);
});

test('TR: a set no handler holds is refused and the selection stays', { skip }, () => {
  assert.deepEqual(run('tr', [`toggle IOH_TDriveAgent ${SWIFT}`, `toggle IOH_Swiftlink ${REU}`, `toggle IOH_None ${TDRIVE}`]),
    ['IOH_TDriveAgent', 'IOH_Swiftlink', 'IOH_TDriveAgent']);
});

test('the services line keeps one width and marks what can not be switched', { skip }, () => {
  const plus = run('tr-plus', ['describe IOH_None', 'describe IOH_TDriveREU', 'describe IOH_MIDI_Datel']);
  assert.deepEqual(plus, ['"TDrive:Off  Swift:Off  REU:Off"', '"TDrive:On   Swift:Off  REU:On "', '"TDrive:Off  Swift:Off  REU:Off"']);
  const tr = run('tr', ['describe IOH_TDriveAgent', 'describe IOH_None']);
  assert.deepEqual(tr, ['"TDrive:On   Swift:--   REU:-- "', '"TDrive:Off  Swift:Off  REU:-- "']);
  for (const line of [...plus, ...tr]) assert.equal(line.length, 32);
});

// Programs the menu pairs with SwiftLink or the REU keep the virtual drive when the default holds TDrive (TDriveSwift_Remap).
test('TR+: a menu program keeps TDrive, and a SwiftLink one the default REU too', { skip }, () => {
  assert.deepEqual(run('tr-plus', [
    'launch IOH_TDrive IOH_Swiftlink', 'launch IOH_TDrive IOH_REU', 'launch IOH_TDriveSwiftREU IOH_Swiftlink',
    'launch IOH_TDriveSwiftREU IOH_REU', 'launch IOH_TDriveREU IOH_Swiftlink', 'launch IOH_TDriveSwift IOH_REU',
  ]), ['IOH_TDriveSwift', 'IOH_TDriveREU', 'IOH_TDriveSwiftREU', 'IOH_TDriveREU', 'IOH_TDriveSwiftREU', 'IOH_TDriveREU']);
});

function sourceHex(file, name) {
  const text = fs.readFileSync(path.join(COMMON, file), 'utf8');
  const m = new RegExp(`#define\\s+${name}\\s+(0x[0-9a-fA-F]+|\\d+)`).exec(text);
  assert.ok(m, `${name} in ${file}`);
  return Number(m[1]);
}

// The combined handlers split the pages at TD_MboxBase (IO1: SwiftLink below, TDrive above) and VIO_WIN_OFS (IO2: REU below,
// TDrive above); the map has to agree, or it would allow a set whose handler routes a register to the wrong service.
test('TR+: the IO map agrees with where the combined handlers split the IO pages', { skip }, () => {
  const mbox = sourceHex('IO_Handlers/IOH_TDrive.c', 'TD_MboxBase');
  const win = sourceHex('tdrive/tdrive_io.h', 'VIO_WIN_OFS');
  const enhanced = sourceHex('IO_Handlers/IOH_Swiftlink.c', 'IORegEnhancedSpeed');
  const claims = run('tr-plus', ['claims']).map((l) => {
    const [service, page, lo, hi, kind] = l.split(' ');
    return { service, page, lo: Number(lo), hi: Number(hi), kind };
  });
  const hard = (s, p) => claims.filter((c) => c.service === s && c.page === p && c.kind === 'hard');
  assert.equal(Math.min(...hard('TDrive', 'IO1').map((c) => c.lo)), mbox);
  assert.equal(Math.min(...hard('TDrive', 'IO2').map((c) => c.lo)), win);
  assert.ok(hard('Swift', 'IO1').every((c) => c.hi < mbox));
  assert.ok(hard('Swift', 'IO1').some((c) => c.lo <= enhanced && enhanced <= c.hi));
  assert.ok(hard('REU', 'IO2').every((c) => c.hi < win));
});
