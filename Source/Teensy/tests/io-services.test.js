// SPDX-License-Identifier: MIT
// The Multi IO service sets (IO_Handlers/IOServices.h): which services each board runs together, the settings page's rows and
// their settings, the a/A list cut to Special IO Off / On, menu programs' sets and the default services they keep, older settings
// moving over, and that the IO map agrees with the handlers' own register splits.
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

const MIDI = 1, SWIFT = 2, REU = 4, GEORAM = 8, MOUSE = 16, KERNAL = 32, AGENT = 64, KREPL = 128, DEBUG = 256;
const DATEL = 0, SEQUENTIAL = 1, PASSPORT = 2, NAMESOFT = 3, REU128 = 4;
const TYPES = [DATEL, SEQUENTIAL, PASSPORT, NAMESOFT];
const ROW = { midi: 0, swift: 1, reu: 2, georam: 3, krepl: 4, tdrive: 5, debug: 6, mouse: 7 };

const fits = (board, mask, cfg = DATEL) => run(board, [`fits ${mask} ${cfg}`])[0] === 'fits';
const steps = (board, mask, cfg, row, n) => {
  const out = [];
  for (let i = 0; i < n; i++) {
    [mask, cfg] = run(board, [`steprow ${mask} ${cfg} ${row}`])[0].split(' ').map(Number);
    out.push(`${mask} ${cfg}`);
  }
  return out;
};

test('the REU, Kernal Replace and TDrive KERNAL are TR+ only; GeoRAM, Debug and the rest run on both', { skip }, () => {
  assert.deepEqual(run('tr-plus', ['board']), [String(MIDI | SWIFT | REU | GEORAM | MOUSE | KERNAL | AGENT | KREPL | DEBUG)]);
  assert.deepEqual(run('tr', ['board']), [String(MIDI | SWIFT | GEORAM | MOUSE | AGENT | DEBUG)]);
  for (const bit of [REU, KERNAL, KREPL]) assert.ok(!fits('tr', bit), `bit ${bit} on the TR`);
  assert.ok(!fits('tr', 512) && !fits('tr-plus', 512), 'no tenth service');
});

test('every service runs on its own, MIDI as each type and the REU at both sizes', { skip }, () => {
  for (const bit of [SWIFT, REU, GEORAM, MOUSE, KERNAL, AGENT, KREPL, DEBUG]) assert.ok(fits('tr-plus', bit), `bit ${bit}`);
  for (const bit of [SWIFT, GEORAM, MOUSE, AGENT, DEBUG]) assert.ok(fits('tr', bit), `bit ${bit}`);
  assert.ok(fits('tr-plus', REU, REU128));
  for (const type of TYPES) {
    assert.ok(fits('tr-plus', MIDI, type));
    assert.ok(fits('tr', MIDI, type));
  }
});

test('MIDI sits beside SwiftLink only as a Passport interface', { skip }, () => {
  assert.deepEqual(TYPES.map((t) => fits('tr-plus', MIDI | SWIFT, t)), [false, false, true, false]);
  assert.deepEqual(TYPES.map((t) => fits('tr', MIDI | SWIFT, t)), [false, false, true, false]);
});

test('sets that share a register or a resource are kept apart', { skip }, () => {
  for (const type of TYPES) assert.ok(!fits('tr-plus', MIDI | REU, type), 'MIDI and the REU both drive the IRQ');
  assert.ok(!fits('tr', GEORAM | SWIFT), 'GeoRAM fills IO1');
  assert.ok(!fits('tr-plus', GEORAM | REU), 'GeoRAM and the REU both take the RAM banks');
  assert.ok(!fits('tr-plus', KERNAL | AGENT), 'one TDrive at a time');
  assert.ok(!fits('tr-plus', KERNAL | KREPL), 'TDrive KERNAL and Kernal Replace both own the bus snoop');
  assert.ok(fits('tr-plus', KREPL | REU | SWIFT), 'Kernal Replace shares the snoop with the REU, and answers no register');
  assert.ok(fits('tr-plus', KREPL | AGENT), 'Kernal Replace beside the agent');
  assert.ok(fits('tr-plus', AGENT | MOUSE) && fits('tr', AGENT | MOUSE), 'the mouse alone fits below the agent, in IO1');
  assert.ok(!fits('tr-plus', AGENT | REU), 'both answer $DF00-$DF0A');
  assert.ok(!fits('tr-plus', REU | MOUSE | SWIFT), 'beside the REU the mouse moves to IO1');
  assert.ok(fits('tr-plus', REU | MOUSE | KERNAL), 'the mouse alone fits below the TDrive mailbox in IO1');
  for (const set of [SWIFT | REU | KERNAL, REU | MOUSE, MOUSE | KERNAL | SWIFT, SWIFT | AGENT, GEORAM | MOUSE]) {
    assert.ok(fits('tr-plus', set), `set ${set}`);
  }
  assert.ok(fits('tr-plus', MIDI | SWIFT | MOUSE | KERNAL, PASSPORT));
  assert.ok(fits('tr-plus', MIDI | AGENT, DATEL));
  assert.ok(!fits('tr-plus', MIDI | AGENT, PASSPORT));
});

test('Debug runs beside any set: it answers no register and holds nothing', { skip }, () => {
  for (const board of ['tr', 'tr-plus']) {
    const all = run(board, ['fitting 0'])[0].split(' ').map(Number);
    for (const m of all.filter((m) => !(m & DEBUG))) assert.ok(all.includes(m | DEBUG), `${board} set ${m} with Debug`);
  }
});

test('each row steps through its settings, skipping those that do not fit, and back to Off', { skip }, () => {
  assert.deepEqual(steps('tr-plus', 0, 0, ROW.midi, 5), ['1 0', '1 1', '1 2', '1 3', '0 3']);
  assert.deepEqual(steps('tr-plus', SWIFT, 0, ROW.midi, 2), [`${SWIFT | MIDI} ${PASSPORT}`, `${SWIFT} ${PASSPORT}`]);
  assert.deepEqual(steps('tr-plus', 0, 0, ROW.reu, 3), [`${REU} ${REU128}`, `${REU} 0`, '0 0']);
  assert.deepEqual(steps('tr-plus', 0, 0, ROW.tdrive, 3), [`${KERNAL} 0`, `${AGENT} 0`, '0 0']);
  assert.deepEqual(steps('tr-plus', KREPL, 0, ROW.tdrive, 2), [`${KREPL | AGENT} 0`, `${KREPL} 0`],
    'with Kernal Replace on, TDrive skips KERNAL');
  assert.deepEqual(steps('tr-plus', KERNAL, 0, ROW.krepl, 1), [`${KERNAL} 0`], 'Kernal Replace cannot join TDrive KERNAL');
  assert.deepEqual(steps('tr-plus', REU, 0, ROW.georam, 1), [`${REU} 0`], 'GeoRAM cannot join the REU');
  assert.deepEqual(steps('tr-plus', 0, 0, ROW.georam, 2), [`${GEORAM} 0`, '0 0'], 'GeoRAM on the TR+');
  assert.deepEqual(steps('tr', 0, 0, ROW.tdrive, 2), [`${AGENT} 0`, '0 0'], 'the TR: the agent only');
  assert.deepEqual(steps('tr', 0, 0, ROW.reu, 1), ['0 0'], 'the TR: no REU');
  assert.deepEqual(steps('tr-plus', MIDI | AGENT, DATEL, ROW.debug, 2), [`${MIDI | AGENT | DEBUG} ${DATEL}`, `${MIDI | AGENT} ${DATEL}`]);
  assert.deepEqual(steps('tr-plus', 0, 0, 9, 1), ['0 0'], 'no row past the mouse');
});

test('the settings fields: Special IO On / Off, then each row in key order, each a fixed width', { skip }, () => {
  const size = Number(run('tr-plus', ['describesize'])[0]);
  const widths = [3, 13, 3, 5, 3, 3, 6, 3, 3];
  const parse = (line) => {
    const fields = [...line.matchAll(/"([^"]*)"/g)].map((m) => m[1]);
    assert.equal(Number(line.split(' ').at(-1)), size, 'the fields fill IOS_DescribeSize');
    assert.deepEqual(fields.map((f) => f.length), widths);
    return fields.map((f) => f.trimEnd());
  };
  //                                                          a      h MIDI          i SwiftLink  j REU  k GeoRAM  l KRepl  m TDrive  n Debug  o Mouse
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${KERNAL | SWIFT} ${PASSPORT}`])[0]),
    ['On', 'Off', 'On', 'Off', '--', '--', 'KERNAL', 'Off', 'Off']);
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${MIDI | SWIFT | MOUSE | KERNAL} ${PASSPORT | REU128}`])[0]),
    ['On', 'Passport/Sent', 'On', '--', '--', '--', 'KERNAL', 'Off', 'On']);
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${REU | KREPL | DEBUG} ${REU128}`])[0]),
    ['On', '--', 'Off', '128KB', '--', 'On', '--', 'On', 'Off'], 'beside the REU only the TDrive KERNAL would fit, and Kernal Replace holds the snoop');
  assert.deepEqual(parse(run('tr', [`describe 0 ${AGENT} ${NAMESOFT}`])[0]),
    ['Off', 'Off', 'Off', '--', '--', '--', 'Agent', 'Off', 'Off']);
});

test('the settings page prints the nine fields where they fit on the line', { skip }, () => {
  const asm = fs.readFileSync(path.join(import.meta.dirname, '..', '..', 'C64', 'SettingsMenu', 'source', 'Pg_TRSettings.asm'),
    'utf8');
  const calls = [...asm.matchAll(/^(?:\+)?\s*\+MultiIOField\s+(\d+),\s*(\d+)/gm)].map((m) => [Number(m[1]), Number(m[2])]);
  const widths = [3, 13, 3, 5, 3, 3, 6, 3, 3];
  assert.equal(calls.length, widths.length);
  calls.forEach(([, col], i) => assert.ok(col + widths[i] <= 40, `field ${i} at column ${col}`));
  const seen = new Set();
  calls.forEach(([row, col], i) => {
    for (let c = col; c < col + widths[i]; c++) {
      assert.ok(!seen.has(`${row}:${c}`), `field ${i} overlaps another at row ${row}, column ${c}`);
      seen.add(`${row}:${c}`);
    }
  });
});

test('the a/A list holds Special IO Off and On only', { skip }, () => {
  for (const board of ['tr', 'tr-plus']) {
    assert.deepEqual(run(board, ['list']), ['IOH_None', 'IOH_MultiIO']);
    assert.deepEqual(run(board, ['step IOH_None IOH_Swiftlink', 'step IOH_MultiIO IOH_TeensyROM', 'step IOH_MultiIO IOH_TDriveAgent',
      'step IOH_None IOH_None']), ['IOH_MultiIO', 'IOH_None', 'IOH_None', 'IOH_None']);
  }
  assert.deepEqual(run('tr-plus', ['step IOH_USBMouse IOH_UsbKbd', 'step IOH_UsbKbd IOH_TDrive']), ['IOH_MultiIO', 'IOH_MultiIO']);
});

test('menu programs have sets that fit on their own', { skip }, () => {
  const sets = ['MIO_SwiftLink', 'MIO_USBMouse', 'MIO_REU', 'MIO_MIDIDatel', 'MIO_MIDISequential', 'MIO_MIDIPassport', 'MIO_TDrive'];
  assert.deepEqual(run('tr-plus', sets.map((s) => `menuset ${s}`)),
    [`${SWIFT} 0`, `${MOUSE} 0`, `${REU} 0`, `${MIDI} ${DATEL}`, `${MIDI} ${SEQUENTIAL}`, `${MIDI} ${PASSPORT}`, `${KERNAL} 0`]);
  assert.deepEqual(run('tr', ['menuset MIO_TDrive', 'menuset MIO_REU']), [`${AGENT} 0`, '0 0']);
  for (const board of ['tr', 'tr-plus']) {
    for (const line of run(board, sets.map((s) => `menuset ${s}`)).filter((l) => l !== '0 0')) {
      const [mask, cfg] = line.split(' ').map(Number);
      assert.ok(fits(board, mask, cfg), `${board} ${line}`);
    }
  }
});

// Programs the menu pairs with a set keep the default set's TDrive, Kernal Replace and Debug, and a SwiftLink one the REU too.
test('a menu program keeps the default TDrive, Kernal Replace and Debug, and a SwiftLink one the default REU too', { skip }, () => {
  assert.deepEqual(run('tr-plus', [
    `launch ${KERNAL | REU} MIO_SwiftLink`, `launch ${KERNAL | SWIFT | REU} MIO_REU`, `launch ${KERNAL} MIO_MIDIPassport`,
    `launch ${AGENT} MIO_MIDIPassport`, `launch ${AGENT | MIDI} MIO_SwiftLink`, `launch ${KREPL | DEBUG | GEORAM} MIO_MIDIDatel`,
    `launch ${KREPL} MIO_TDrive`,
  ]), [`${KERNAL | SWIFT | REU} fits`, `${KERNAL | REU} fits`, `${KERNAL | MIDI} fits`, `${AGENT | MIDI} no`,
    `${AGENT | SWIFT} fits`, `${KREPL | DEBUG | MIDI} fits`, `${KREPL | KERNAL} no`]);
  assert.deepEqual(run('tr', [`launch ${AGENT} MIO_SwiftLink`]), [`${AGENT | SWIFT} fits`]);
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
    assert.deepEqual(run(board, ['saved 255 255 255', 'saved 0 0 0', 'saved 0 2 0']), ['0 7', '0 0', '0 0'],
      'unwritten bytes or bits past Debug');
    assert.deepEqual(run(board, ['saved 0 1 0']), [`${DEBUG} 0`], 'Debug lives in the second byte');
  }
  assert.deepEqual(run('tr-plus', [`saved ${KERNAL | AGENT} 0 0`, `saved ${KERNAL | KREPL} 0 0`]), ['0 0', '0 0']);
  assert.deepEqual(run('tr-plus', [`saved ${REU | KERNAL} 0 ${REU128 | SEQUENTIAL}`, `saved ${GEORAM} 0 0`]),
    [`${REU | KERNAL} ${REU128 | SEQUENTIAL}`, `${GEORAM} 0`]);
  // the TR has only the agent, so it keeps that from a TR+ set
  assert.deepEqual(run('tr', [`saved ${KERNAL | AGENT} 0 0`]), [`${AGENT} 0`]);
  assert.deepEqual(run('tr', [`saved ${GEORAM | MOUSE} 0 0`, `saved ${REU} 0 0`]), [`${GEORAM | MOUSE} 0`, '0 0']);
});

test('an older a/A setting moves to Special IO On with the set that runs the same services', { skip }, () => {
  // a TR+ setting from TDrive 0.9.0.80/81 (version 0): TDrive 12, +SwiftLink 13, +SwiftLink+REU 14, +REU 15, Agent 16, TeensyROM 17
  assert.deepEqual(run('tr-plus', ['migrate 11 0 0 0', 'migrate 12 0 0 0', 'migrate 13 0 0 0', 'migrate 14 0 0 0', 'migrate 15 0 0 0',
    'migrate 16 0 0 0', 'migrate 17 0 0 0']), [`IOH_MultiIO ${MOUSE} 0`, `IOH_MultiIO ${KERNAL} 0`, `IOH_MultiIO ${KERNAL | SWIFT} 0`,
    `IOH_MultiIO ${KERNAL | SWIFT | REU} 0`, `IOH_MultiIO ${KERNAL | REU} 0`, `IOH_MultiIO ${AGENT} 0`, 'IOH_None 0 0']);
  // the single services of the a/A list as it stood before (version 1)
  assert.deepEqual(run('tr-plus', ['migrate 0 1 0 0', 'migrate 1 1 0 0', 'migrate 3 1 0 0', 'migrate 6 1 0 0', 'migrate 7 1 0 0',
    'migrate 8 1 0 0', 'migrate 10 1 0 0', 'migrate 13 1 0 0']), ['IOH_None 0 0', `IOH_MultiIO ${SWIFT} 0`,
    `IOH_MultiIO ${MIDI} ${SEQUENTIAL}`, `IOH_MultiIO ${REU} 0`, `IOH_MultiIO ${KREPL} 0`, `IOH_MultiIO ${DEBUG} 0`,
    `IOH_MultiIO ${GEORAM | MOUSE} 0`, `IOH_MultiIO ${AGENT} 0`]);
  // the Multi IO builds before the USB Keyboard slot (versions 1 and 2): TDrive 12, Agent 13, Multi IO 14, TeensyROM 15
  assert.deepEqual(run('tr-plus', ['migrate 12 2 0 0', `migrate 14 2 ${KERNAL | REU} ${REU128}`, 'migrate 14 2 0 0', 'migrate 15 2 0 0']),
    [`IOH_MultiIO ${KERNAL} 0`, `IOH_MultiIO ${KERNAL | REU} ${REU128}`, 'IOH_MultiIO 0 0', 'IOH_None 0 0']);
  // the TR: from TDrive 0.9.0.80/81, Agent 9 and TeensyROM 10; from the earlier Multi IO builds, Agent 9, Multi IO 10, TeensyROM 11
  assert.deepEqual(run('tr', ['migrate 6 1 0 0', 'migrate 7 1 0 0', 'migrate 8 0 0 0', 'migrate 9 0 0 0', 'migrate 10 0 0 0',
    'migrate 11 0 0 0']), [`IOH_MultiIO ${DEBUG} 0`, `IOH_MultiIO ${GEORAM | MOUSE} 0`, `IOH_MultiIO ${MOUSE} 0`,
    `IOH_MultiIO ${AGENT} 0`, 'IOH_None 0 0', 'IOH_None 0 0']);
  assert.deepEqual(run('tr', ['migrate 9 2 0 0', `migrate 10 2 ${MOUSE} 0`, 'migrate 11 2 0 0']),
    [`IOH_MultiIO ${AGENT} 0`, `IOH_MultiIO ${MOUSE} 0`, 'IOH_None 0 0']);
});

test('USB Keyboard keeps its upstream number, and TDrive and Multi IO come after it', { skip }, () => {
  // upstream PR 124 puts USB Keyboard right after USB Mouse; a saved Special IO is a number, so nothing after it may move
  assert.deepEqual(run('tr-plus', ['num IOH_USBMouse', 'num IOH_UsbKbd', 'num IOH_TDrive', 'num IOH_TDriveAgent', 'num IOH_MultiIO']),
    ['11', '12', '13', '14', '15']);
  assert.deepEqual(run('tr', ['num IOH_USBMouse', 'num IOH_UsbKbd', 'num IOH_TDriveAgent', 'num IOH_MultiIO']), ['8', '9', '10', '11']);
  for (const board of ['tr', 'tr-plus']) assert.ok(!run(board, ['list']).includes('IOH_UsbKbd'), `${board}: the slot isn't in the a/A list`);
});
