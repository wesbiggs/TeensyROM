// SPDX-License-Identifier: MIT
// The Multi IO service sets (IO_Handlers/IOServices.h): which services each board runs together, the settings page switches
// and their states, the a/A list without the TDrive handlers, menu launches that keep TDrive, and that the IO map agrees with
// the handlers' own register splits.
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

const MIDI = 1, SWIFT = 2, REU = 4, GEORAM = 8, MOUSE = 16, KERNAL = 32, AGENT = 64, RESERVED = 128;
const DATEL = 0, SEQUENTIAL = 1, PASSPORT = 2, NAMESOFT = 3;
const TYPES = [DATEL, SEQUENTIAL, PASSPORT, NAMESOFT];

const fits = (board, mask, type = DATEL) => run(board, [`fits ${mask} ${type}`])[0] === 'fits';

test('the REU and TDrive KERNAL are TR+ only, GeoRAM TR only; bit 7 is reserved', { skip }, () => {
  assert.deepEqual(run('tr-plus', ['board']), [String(MIDI | SWIFT | REU | MOUSE | KERNAL | AGENT)]);
  assert.deepEqual(run('tr', ['board']), [String(MIDI | SWIFT | GEORAM | MOUSE | AGENT)]);
  for (const board of ['tr', 'tr-plus']) {
    assert.ok(!fits(board, RESERVED));
    assert.deepEqual(run(board, [`toggle 0 0 ${RESERVED}`]), ['0']);
  }
  for (const bit of [REU, KERNAL]) {
    assert.ok(!fits('tr', bit), `bit ${bit} on the TR`);
    assert.deepEqual(run('tr', [`toggle 0 0 ${bit}`]), ['0']);
  }
  assert.ok(!fits('tr-plus', GEORAM), 'the TR+ uses the REU instead');
  assert.deepEqual(run('tr-plus', [`toggle 0 0 ${GEORAM}`, `toggle ${REU} 0 ${GEORAM}`]), ['0', String(REU)]);
});

test('every service runs on its own, MIDI as each type', { skip }, () => {
  for (const bit of [SWIFT, REU, MOUSE, KERNAL, AGENT]) assert.ok(fits('tr-plus', bit), `bit ${bit}`);
  for (const bit of [SWIFT, GEORAM, MOUSE, AGENT]) assert.ok(fits('tr', bit), `bit ${bit}`);
  assert.ok(fits('tr', GEORAM | MOUSE), 'GeoRAM and the mouse on the TR');
  assert.ok(!fits('tr', GEORAM | AGENT), 'GeoRAM fills IO1 on the TR too');
  for (const type of TYPES) {
    assert.ok(fits('tr-plus', MIDI, type));
    assert.ok(fits('tr', MIDI, type));
  }
});

test('MIDI sits beside SwiftLink only as a Passport interface', { skip }, () => {
  assert.deepEqual(TYPES.map((t) => fits('tr-plus', MIDI | SWIFT, t)), [false, false, true, false]);
  assert.deepEqual(TYPES.map((t) => fits('tr', MIDI | SWIFT, t)), [false, false, true, false]);
});

test('TR+: sets that share a register or a resource are kept apart', { skip }, () => {
  for (const type of TYPES) assert.ok(!fits('tr-plus', MIDI | REU, type), 'MIDI and the REU both drive the IRQ');
  assert.ok(!fits('tr', GEORAM | SWIFT), 'GeoRAM fills IO1');
  assert.ok(!fits('tr-plus', KERNAL | AGENT), 'one TDrive at a time');
  assert.ok(fits('tr-plus', AGENT | MOUSE) && fits('tr', AGENT | MOUSE), 'the mouse alone fits below the agent, in IO1');
  assert.ok(!fits('tr-plus', AGENT | REU), 'both answer $DF00-$DF0A');
  assert.ok(!fits('tr-plus', REU | MOUSE | SWIFT), 'beside the REU the mouse moves to IO1');
  assert.ok(fits('tr-plus', REU | MOUSE | KERNAL), 'the mouse alone fits below the TDrive mailbox in IO1');
  assert.ok(!fits('tr-plus', REU | MOUSE | KERNAL | SWIFT), 'SwiftLink and the mouse both want low IO1');
  for (const set of [SWIFT | REU | KERNAL, REU | MOUSE, MOUSE | KERNAL | SWIFT, SWIFT | AGENT]) {
    assert.ok(fits('tr-plus', set), `set ${set}`);
  }
  assert.ok(fits('tr-plus', MIDI | SWIFT | MOUSE | KERNAL, PASSPORT));
  assert.ok(fits('tr-plus', MIDI | AGENT, DATEL));
  assert.ok(!fits('tr-plus', MIDI | AGENT, PASSPORT));
});

test('a switch turns one service on or off, and on only when the set still fits', { skip }, () => {
  assert.deepEqual(run('tr-plus', [
    `toggle 0 0 ${KERNAL}`, `toggle ${KERNAL} 0 ${SWIFT}`, `toggle ${KERNAL | SWIFT} 0 ${REU}`,
    `toggle ${KERNAL | SWIFT | REU} 0 ${SWIFT}`, `toggle ${SWIFT} ${DATEL} ${MIDI}`, `toggle ${SWIFT} ${PASSPORT} ${MIDI}`,
    `toggle 0 0 ${MIDI | SWIFT}`,
  ]), [KERNAL, KERNAL | SWIFT, KERNAL | SWIFT | REU, KERNAL | REU, SWIFT, MIDI | SWIFT, 0].map(String));
});

test('switching on one TDrive switches off the other', { skip }, () => {
  assert.deepEqual(run('tr-plus', [
    `toggle ${KERNAL | SWIFT} 0 ${AGENT}`, `toggle ${AGENT | SWIFT} 0 ${KERNAL}`, `toggle ${KERNAL | REU} 0 ${AGENT}`,
  ]), [AGENT | SWIFT, KERNAL | SWIFT, KERNAL | REU].map(String));
});

test('the MIDI type key steps to the next type that fits the set', { skip }, () => {
  assert.deepEqual(run('tr-plus', [
    'midinext 0 0', 'midinext 0 3', `midinext ${MIDI | SWIFT} ${PASSPORT}`, `midinext ${MIDI | AGENT} ${SEQUENTIAL}`,
    `midinext ${MIDI | AGENT} ${NAMESOFT}`, `midinext ${SWIFT} ${PASSPORT}`,
  ]), ['1', '0', String(PASSPORT), String(NAMESOFT), String(DATEL), String(NAMESOFT)]);
});

test('the settings fields: a state per service in bit order, then the MIDI type, each a fixed width', { skip }, () => {
  const size = Number(run('tr-plus', ['describesize'])[0]);
  const parse = (line) => {
    const fields = [...line.matchAll(/"([^"]*)"/g)].map((m) => m[1]);
    const used = Number(line.split(' ').at(-1));
    assert.equal(used, size, 'the fields fill IOS_DescribeSize');
    assert.deepEqual(fields.slice(0, 7).map((f) => f.length), [3, 3, 3, 3, 3, 3, 3]);
    assert.equal(fields[7].length, 12);
    return fields.map((f) => f.trimEnd());
  };
  assert.deepEqual(parse(run('tr-plus', [`describe ${KERNAL | SWIFT} ${PASSPORT}`])[0]),
    ['Off', 'On', 'Off', '--', 'Off', 'On', 'Off', 'Passport']);
  assert.deepEqual(parse(run('tr-plus', [`describe ${KERNAL | SWIFT} ${DATEL}`])[0]),
    ['--', 'On', 'Off', '--', 'Off', 'On', 'Off', 'Datel/Siel']);
  assert.deepEqual(parse(run('tr', [`describe ${AGENT} ${NAMESOFT}`])[0]),
    ['Off', 'Off', '--', '--', 'Off', '--', 'On', 'Namesoft IRQ']);
});

test('the settings page prints each field where it fits on the line', { skip }, () => {
  const asm = fs.readFileSync(path.join(import.meta.dirname, '..', '..', 'C64', 'SettingsMenu', 'source', 'Pg_TRSettings.asm'),
    'utf8');
  const calls = [...asm.matchAll(/^\s*\+MultiIOField\s+(\d+),\s*(\d+)/gm)].map((m) => [Number(m[1]), Number(m[2])]);
  assert.equal(calls.length, 8);
  calls.forEach(([, col], i) => assert.ok(col + (i === 7 ? 12 : 3) <= 40, `field ${i} at column ${col}`));
});

test('the a/A list leaves out the TDrive handlers and ends with Multi IO', { skip }, () => {
  for (const board of ['tr', 'tr-plus']) {
    const list = run(board, ['list']);
    for (const h of ['IOH_TDrive', 'IOH_TDriveAgent']) {
      assert.ok(!list.includes(h), `${h} in the ${board} list`);
    }
    assert.equal(list[0], 'IOH_None');
    assert.equal(list.at(-1), 'IOH_MultiIO');
    assert.equal(list.includes('IOH_GeoRAM'), board === 'tr', `GeoRAM in the ${board} list`);
  }
  assert.deepEqual(run('tr-plus', ['step IOH_USBMouse IOH_GeoRAM', 'step IOH_GeoRAM IOH_USBMouse']), ['IOH_REU_TRPage', 'IOH_USBMouse']);
  assert.deepEqual(run('tr-plus', [
    'step IOH_USBMouse IOH_TDrive', 'step IOH_MultiIO IOH_TeensyROM', 'step IOH_None IOH_None', 'step IOH_TDrive IOH_TDriveAgent',
  ]), ['IOH_MultiIO', 'IOH_None', 'IOH_None', 'IOH_MultiIO']);
});

test('TR+: the TDrive handlers and single services read as sets that fit', { skip }, () => {
  const sets = run('tr-plus', [
    'maskof IOH_TDrive', 'maskof IOH_TDriveAgent',
    'maskof IOH_REU_TRPage', 'maskof IOH_GeoRAM', 'maskof IOH_MIDI_Passport', 'maskof IOH_EasyFlash',
  ]);
  assert.deepEqual(sets, [
    `${KERNAL} 0`, `${AGENT} 0`,
    `${REU | MOUSE} 0`, `${GEORAM | MOUSE} 0`, `${MIDI} ${PASSPORT}`, '0 0',
  ]);
  for (const line of sets.filter((l) => l !== `${GEORAM | MOUSE} 0`)) {   // GeoRAM: the TR's, so a GeoRAM program runs as it asks
    const [mask, type] = line.split(' ').map(Number);
    assert.ok(fits('tr-plus', mask, type), line);
  }
});

// Programs the menu pairs with a Special IO keep the default set's TDrive, and a SwiftLink one its REU too (TDriveSwift_Remap).
test('a menu program keeps TDrive, and a SwiftLink one the default REU too', { skip }, () => {
  assert.deepEqual(run('tr-plus', [
    `launch ${KERNAL | REU} IOH_Swiftlink`, `launch ${KERNAL | SWIFT | REU} IOH_REU`, `launch ${KERNAL} IOH_MIDI_Passport`,
    `launch ${AGENT} IOH_MIDI_Passport`, `launch ${AGENT | MIDI} IOH_Swiftlink`,
  ]), [`${KERNAL | SWIFT | REU} fits`, `${KERNAL | REU} fits`, `${KERNAL | MIDI} fits`, `${AGENT | MIDI} no`, `${AGENT | SWIFT} fits`]);
  assert.deepEqual(run('tr', [`launch ${AGENT} IOH_Swiftlink`]), [`${AGENT | SWIFT} fits`]);
});

function sourceHex(file, name) {
  const text = fs.readFileSync(path.join(COMMON, file), 'utf8');
  const m = new RegExp(`#define\\s+${name}\\s+(0x[0-9a-fA-F]+|\\d+)`).exec(text);
  assert.ok(m, `${name} in ${file}`);
  return Number(m[1]);
}

// Multi IO hands each register to the service the map names, so the map has to agree with where the handlers themselves answer.
test('the IO map agrees with the registers the handlers answer', { skip }, () => {
  const mbox = sourceHex('IO_Handlers/IOH_TDrive.c', 'TD_MboxBase');
  const win = sourceHex('tdrive/tdrive_io.h', 'VIO_WIN_OFS');
  const enhanced = sourceHex('IO_Handlers/IOH_Swiftlink.c', 'IORegEnhancedSpeed');
  const agent = sourceHex('tdrive/td_agent.h', 'TD_AgentBase') & 0xff;
  const runs = (board, mask, type = DATEL) => run(board, [`map ${mask} ${type}`]).map((l) => {
    const [page, lo, hi, ...service] = l.split(' ');
    return { page, lo: Number(lo), hi: Number(hi), service: service.join(' ') };
  });
  const first = (rs, service, page) => Math.min(...rs.filter((r) => r.service === service && r.page === page).map((r) => r.lo));
  const set = runs('tr-plus', KERNAL | SWIFT | REU);
  assert.equal(first(set, 'TDrive KERNAL', 'IO1'), mbox);
  assert.equal(first(set, 'TDrive KERNAL', 'IO2'), win);
  assert.ok(set.some((r) => r.service === 'SwiftLink' && r.page === 'IO1' && r.lo <= enhanced && enhanced <= r.hi));
  assert.ok(set.filter((r) => r.service === 'SwiftLink').every((r) => r.hi < mbox));
  assert.deepEqual(set.filter((r) => r.service === 'REU'), [{ page: 'IO2', lo: 0, hi: win - 1, service: 'REU' }]);
  assert.equal(first(runs('tr', AGENT), 'TDrive Agent', 'IO1'), agent);
  const mouse = runs('tr-plus', REU | MOUSE).filter((r) => r.service === 'USB Mouse');
  assert.ok(mouse.length > 0 && mouse.every((r) => r.page === 'IO1'), 'beside the REU the mouse answers in IO1');
  assert.ok(runs('tr', GEORAM | MOUSE).filter((r) => r.service === 'USB Mouse').every((r) => r.page === 'IO2' && r.hi < 0x80));
  // the mouse alone: its six registers, and in IO2 the block device's ID that says it is there; no block device
  assert.deepEqual(mouse, [{ page: 'IO1', lo: 0, hi: 5, service: 'USB Mouse' }]);
  assert.deepEqual(runs('tr-plus', SWIFT | MOUSE).filter((r) => r.service === 'USB Mouse'),
    [{ page: 'IO2', lo: 0, hi: 5, service: 'USB Mouse' }, { page: 'IO2', lo: 0x10, hi: 0x12, service: 'USB Mouse' }]);
});

test('saved bytes that were never written, or a set that cannot run here, run nothing', { skip }, () => {
  for (const board of ['tr', 'tr-plus']) {
    assert.deepEqual(run(board, ['saved 255 255', 'saved 0 0', `saved ${RESERVED | MIDI} 2`]), ['0 3', '0 0', '0 2']);
  }
  // the two TDrives collide on the TR+; the TR has only the agent, so it keeps that
  assert.deepEqual(run('tr-plus', [`saved ${KERNAL | AGENT} 0`]), ['0 0']);
  assert.deepEqual(run('tr', [`saved ${KERNAL | AGENT} 0`]), [`${AGENT} 0`]);
  assert.deepEqual(run('tr-plus', [`saved ${REU | KERNAL} 1`, `saved ${GEORAM} 0`]), [`${REU | KERNAL} 1`, '0 0']);
  assert.deepEqual(run('tr', [`saved ${GEORAM | MOUSE} 0`, `saved ${REU} 0`]), [`${GEORAM | MOUSE} 0`, '0 0']);
});

test('a TR+ Special IO saved by TDrive 0.9.0.80/81 moves to the entry or Multi IO set that runs the same services', { skip }, () => {
  // that build's TR+ list after USB Mouse (11): TDrive 12, +SwiftLink 13, +SwiftLink+REU 14, +REU 15, TDrive Agent 16, TeensyROM 17
  const moved = run('tr-plus', ['migrate 11 0', 'migrate 12 0', 'migrate 13 0', 'migrate 14 0', 'migrate 15 0', 'migrate 16 0',
    'migrate 17 0', `migrate 14 ${REU}`, `migrate 3 ${MIDI}`]);
  assert.deepEqual(moved, ['IOH_USBMouse 0', 'IOH_TDrive 0', `IOH_MultiIO ${KERNAL | SWIFT}`, `IOH_MultiIO ${KERNAL | SWIFT | REU}`,
    `IOH_MultiIO ${KERNAL | REU}`, 'IOH_TDriveAgent 0', 'IOH_None 0', `IOH_MultiIO ${REU}`, `IOH_MIDI_Sequential ${MIDI}`]);
  for (const mask of [KERNAL | SWIFT, KERNAL | SWIFT | REU, KERNAL | REU]) assert.ok(fits('tr-plus', mask), `set ${mask}`);
  // the TR's list did not change; only entries past it fall back
  assert.deepEqual(run('tr', ['migrate 8 0', 'migrate 9 0', 'migrate 10 0', 'migrate 11 0']),
    ['IOH_USBMouse 0', 'IOH_TDriveAgent 0', 'IOH_MultiIO 0', 'IOH_None 0']);
});
