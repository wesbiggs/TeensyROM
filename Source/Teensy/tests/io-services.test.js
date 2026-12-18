// SPDX-License-Identifier: MIT
// The Multi IO service sets (IO_Handlers/IOServices.h): which services each board runs together, the settings page's rows and
// their settings, the a/A list cut to Special IO Off / On, menu programs' sets and the default services they keep, and that the
// IO map agrees with the handlers' own register splits.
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
const DATEL = 0, SEQUENTIAL = 1, PASSPORT = 2, NAMESOFT = 3;
const WEB = 4;   // cfg: SwiftLink with the browser
const ALLOW = 128;   // cfg: untested sets allowed
const TYPES = [DATEL, SEQUENTIAL, PASSPORT, NAMESOFT];
const ROW = { midi: 0, swift: 1, reu: 2, georam: 3, krepl: 4, tdrive: 5, debug: 6, mouse: 7, untested: 8 };

const fits = (board, mask, cfg = DATEL) => run(board, [`fits ${mask} ${cfg}`])[0] === 'fits';
const steps = (board, mask, cfg, row, n) => {
  const out = [];
  for (let i = 0; i < n; i++) {
    [mask, cfg] = run(board, [`steprow ${mask} ${cfg} ${row}`])[0].split(' ').map(Number);
    out.push(`${mask} ${cfg}`);
  }
  return out;
};
// steps with untested sets allowed, the cfg shown without that bit: what fits, regardless of what has been tested
const stepsAny = (board, mask, cfg, row, n) =>
  steps(board, mask, cfg | ALLOW, row, n).map((l) => { const [m, c] = l.split(' ').map(Number); return `${m} ${c & ~ALLOW}`; });

test('the REU, Kernal Replace and TDrive KERNAL are TR+ only; GeoRAM, Debug and the rest run on both', { skip }, () => {
  assert.deepEqual(run('tr-plus', ['board']), [String(MIDI | SWIFT | REU | GEORAM | MOUSE | KERNAL | AGENT | KREPL | DEBUG)]);
  assert.deepEqual(run('tr', ['board']), [String(MIDI | SWIFT | GEORAM | MOUSE | AGENT | DEBUG)]);
  for (const bit of [REU, KERNAL, KREPL]) assert.ok(!fits('tr', bit), `bit ${bit} on the TR`);
  assert.ok(!fits('tr', 512) && !fits('tr-plus', 512), 'no tenth service');
});

test('every service runs on its own, MIDI as each type', { skip }, () => {
  for (const bit of [SWIFT, REU, GEORAM, MOUSE, KERNAL, AGENT, KREPL, DEBUG]) assert.ok(fits('tr-plus', bit), `bit ${bit}`);
  for (const bit of [SWIFT, GEORAM, MOUSE, AGENT, DEBUG]) assert.ok(fits('tr', bit), `bit ${bit}`);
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

test('with untested sets allowed, each row steps through its settings, skipping those that do not fit, and back to Off', { skip }, () => {
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.midi, 5), ['1 0', '1 1', '1 2', '1 3', '0 3']);
  assert.deepEqual(stepsAny('tr-plus', SWIFT, 0, ROW.midi, 2), [`${SWIFT | MIDI} ${PASSPORT}`, `${SWIFT} ${PASSPORT}`]);
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.reu, 2), [`${REU} 0`, '0 0'], 'the REU is On or Off, with no size');
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.swift, 3), [`${SWIFT} 0`, `${SWIFT} ${WEB}`, `0 ${WEB}`],
    'SwiftLink: On (a terminal), Web (with the browser), Off');
  assert.deepEqual(stepsAny('tr', MIDI, PASSPORT, ROW.swift, 2), [`${MIDI | SWIFT} ${PASSPORT}`, `${MIDI | SWIFT} ${PASSPORT | WEB}`],
    'the browser bit leaves the MIDI type alone');
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.tdrive, 3), [`${KERNAL} 0`, `${AGENT} 0`, '0 0']);
  assert.deepEqual(stepsAny('tr-plus', KREPL, 0, ROW.tdrive, 2), [`${KREPL | AGENT} 0`, `${KREPL} 0`],
    'with Kernal Replace on, TDrive skips KERNAL');
  assert.deepEqual(stepsAny('tr-plus', KERNAL, 0, ROW.krepl, 1), [`${KERNAL} 0`], 'Kernal Replace cannot join TDrive KERNAL');
  assert.deepEqual(stepsAny('tr-plus', REU, 0, ROW.georam, 1), [`${REU} 0`], 'GeoRAM cannot join the REU');
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.georam, 2), [`${GEORAM} 0`, '0 0'], 'GeoRAM on the TR+');
  assert.deepEqual(stepsAny('tr', 0, 0, ROW.tdrive, 2), [`${AGENT} 0`, '0 0'], 'the TR: the agent only');
  assert.deepEqual(stepsAny('tr', 0, 0, ROW.reu, 1), ['0 0'], 'the TR: no REU');
  assert.deepEqual(stepsAny('tr-plus', MIDI | AGENT, DATEL, ROW.debug, 2), [`${MIDI | AGENT | DEBUG} ${DATEL}`, `${MIDI | AGENT} ${DATEL}`]);
  assert.deepEqual(stepsAny('tr-plus', 0, 0, 9, 1), ['0 0'], 'no row past p');
});

test('only sets run on hardware are offered, unless untested ones are allowed', { skip }, () => {
  assert.deepEqual(run('tr-plus', [`status 0 0`, `status ${SWIFT} 0`, `status ${KERNAL | SWIFT} 0`, `status ${KERNAL | SWIFT | REU} 0`,
    `status ${KERNAL | REU} 0`, `status ${KERNAL | SWIFT | DEBUG} 0`, `status ${SWIFT | REU} 0`, `status ${KERNAL | AGENT} 0`]),
  ['3', '3', '3', '3', '3', '3', '1', '0'], 'none or one service, the listed sets (Debug aside) are tested');
  assert.deepEqual(run('tr', [`status ${AGENT} 0`, `status ${AGENT | SWIFT} 0`]), ['3', '1'], 'the TR lists single services only');
  assert.deepEqual(steps('tr-plus', KERNAL | SWIFT, 0, ROW.reu, 2), [`${KERNAL | SWIFT | REU} 0`, `${KERNAL | SWIFT} 0`]);
  assert.deepEqual(steps('tr-plus', SWIFT, 0, ROW.reu, 1), [`${SWIFT} 0`], 'SwiftLink + REU alone is untested');
  assert.deepEqual(steps('tr-plus', SWIFT, ALLOW, ROW.reu, 1), [`${SWIFT | REU} ${ALLOW}`]);
  assert.deepEqual(steps('tr-plus', KERNAL | SWIFT | REU, 0, ROW.tdrive, 1), [`${KERNAL | SWIFT | REU} 0`],
    'TDrive stays: turning it off or to the agent would leave an untested set');
  assert.deepEqual(steps('tr-plus', 0, 0, ROW.untested, 2), [`0 ${ALLOW}`, '0 0']);
  assert.deepEqual(steps('tr-plus', KERNAL | SWIFT, ALLOW | PASSPORT, ROW.untested, 1), [`${KERNAL | SWIFT} ${PASSPORT}`],
    'hiding untested sets keeps a tested one');
  assert.deepEqual(steps('tr-plus', SWIFT | REU, ALLOW | WEB, ROW.untested, 1), [`0 ${WEB}`], 'and clears an untested one');
  assert.deepEqual(run('tr-plus', [`saved ${SWIFT | REU} 0 0`, `saved ${SWIFT | REU} 0 ${ALLOW}`]), ['0 0', `${SWIFT | REU} ${ALLOW}`]);
});

test('the settings fields: Special IO On / Off, then each row in key order, each a fixed width', { skip }, () => {
  const size = Number(run('tr-plus', ['describesize'])[0]);
  const widths = [3, 13, 3, 3, 3, 3, 6, 3, 3, 5];
  const parse = (line) => {
    const fields = [...line.matchAll(/"([^"]*)"/g)].map((m) => m[1]);
    assert.equal(Number(line.split(' ').at(-1)), size, 'the fields fill IOS_DescribeSize');
    assert.deepEqual(fields.map((f) => f.length), widths);
    return fields.map((f) => f.trimEnd());
  };
  //                                                          a      h MIDI          i SwiftLink  j REU  k GeoRAM  l KRepl  m TDrive  n Debug  o Mouse  p untested
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${KERNAL | SWIFT} ${PASSPORT}`])[0]),
    ['On', '--', 'On', 'Off', '--', '--', 'KERNAL', 'Off', '--', 'Hide'], 'beside a tested pair, only the REU and Debug keep it tested');
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${KERNAL | SWIFT} ${PASSPORT | ALLOW}`])[0]),
    ['On', 'Off', 'On', 'Off', '--', '--', 'KERNAL', 'Off', 'Off', 'Allow']);
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${MIDI | SWIFT | MOUSE | KERNAL} ${PASSPORT | ALLOW}`])[0]),
    ['On', 'Passport/Sent', 'On', '--', '--', '--', 'KERNAL', 'Off', 'On', 'Allow']);
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${REU | KREPL | DEBUG} ${DATEL | ALLOW}`])[0]),
    ['On', '--', 'Off', 'On', '--', 'On', '--', 'On', 'Off', 'Allow'], 'beside the REU only the TDrive KERNAL would fit, and Kernal Replace holds the snoop');
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${SWIFT} ${WEB}`])[0])[2], 'Web');
  assert.deepEqual(parse(run('tr', [`describe 0 ${AGENT} ${NAMESOFT}`])[0]),
    ['Off', '--', '--', '--', '--', '--', 'Agent', 'Off', '--', 'Hide']);
});

test('the settings page prints the ten fields where they fit on the line', { skip }, () => {
  const asm = fs.readFileSync(path.join(import.meta.dirname, '..', '..', 'C64', 'SettingsMenu', 'source', 'Pg_TRSettings.asm'),
    'utf8');
  const calls = [...asm.matchAll(/^(?:\+)?\s*\+MultiIOField\s+(\d+),\s*(\d+)/gm)].map((m) => [Number(m[1]), Number(m[2])]);
  const widths = [3, 13, 3, 3, 3, 3, 6, 3, 3, 5];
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
  const sets = ['MIO_SwiftLink', 'MIO_USBMouse', 'MIO_REU', 'MIO_MIDIDatel', 'MIO_MIDISequential', 'MIO_MIDIPassport', 'MIO_TDrive',
    'MIO_SwiftLinkTDrive'];
  assert.deepEqual(run('tr-plus', sets.map((s) => `menuset ${s}`)),
    [`${SWIFT} ${WEB}`, `${MOUSE} 0`, `${REU} 0`, `${MIDI} ${DATEL}`, `${MIDI} ${SEQUENTIAL}`, `${MIDI} ${PASSPORT}`, `${KERNAL} 0`,
      `${SWIFT | KERNAL} ${WEB}`]);
  assert.deepEqual(run('tr', ['menuset MIO_TDrive', 'menuset MIO_REU']), [`${AGENT} 0`, '0 0']);
  for (const board of ['tr', 'tr-plus']) {
    for (const line of run(board, sets.map((s) => `menuset ${s}`)).filter((l) => l !== '0 0')) {
      const [mask, cfg] = line.split(' ').map(Number);
      assert.ok(fits(board, mask, cfg), `${board} ${line}`);
    }
  }
});

// Programs the menu pairs with a set keep the default set's TDrive, Kernal Replace and Debug, and a terminal the default REU too
// (IOSMenuSets); the REU tests run exactly their set. A merge that isn't allowed (doesn't fit, or untested while those are hidden)
// runs the program's own set, or that without its TDrive.
test('menu programs run their row of IOSMenuSets under the default set', { skip }, () => {
  assert.deepEqual(run('tr-plus', [
    `launch ${KERNAL | REU} MIO_SwiftLink 0`, `launch ${KERNAL | SWIFT | REU} MIO_REU 0`, `launch ${KERNAL} MIO_MIDIPassport 0`,
    `launch ${KREPL} MIO_TDrive 0`, `launch ${KERNAL | MOUSE} MIO_TDrive ${WEB}`, `launch ${AGENT | DEBUG} MIO_TDrive 0`,
  ]), [`${KERNAL | SWIFT | REU} ${WEB}`, `${REU} 0`, `${MIDI} ${PASSPORT}`, `${KERNAL} 0`, `${KERNAL | MOUSE} ${WEB}`,
    `${AGENT | DEBUG} 0`]);
  // with untested sets allowed, whatever fits
  assert.deepEqual(run('tr-plus', [
    `launch ${KERNAL} MIO_MIDIPassport ${ALLOW}`, `launch ${AGENT} MIO_MIDIPassport ${ALLOW}`,
    `launch ${AGENT | MIDI} MIO_SwiftLink ${ALLOW | PASSPORT}`, `launch ${KREPL | DEBUG | GEORAM} MIO_MIDIDatel ${ALLOW | WEB | SEQUENTIAL}`,
    `launch ${KREPL} MIO_TDrive ${ALLOW}`,
  ]), [`${KERNAL | MIDI} ${ALLOW | PASSPORT}`, `${MIDI} ${ALLOW | PASSPORT}`, `${AGENT | SWIFT} ${ALLOW | WEB | PASSPORT}`,
    `${KREPL | DEBUG | MIDI} ${ALLOW | WEB | DATEL}`, `${KERNAL} ${ALLOW}`]);
  // CCGMS: SwiftLink with the board's TDrive, which replaces the default's
  assert.deepEqual(run('tr-plus', [`launch 0 MIO_SwiftLinkTDrive 0`, `launch ${AGENT | REU} MIO_SwiftLinkTDrive 0`,
    `launch ${KREPL} MIO_SwiftLinkTDrive 0`]),
    [`${SWIFT | KERNAL} ${WEB}`, `${SWIFT | KERNAL | REU} ${WEB}`, `${SWIFT | KERNAL} ${WEB}`]);
  // the TR has tested single services only, so its SwiftLink programs run SwiftLink alone unless untested sets are allowed
  assert.deepEqual(run('tr', [`launch ${AGENT} MIO_SwiftLink 0`, 'launch 0 MIO_SwiftLinkTDrive 0', 'launch 0 MIO_REU 0',
    `launch ${AGENT} MIO_SwiftLink ${ALLOW}`, `launch 0 MIO_SwiftLinkTDrive ${ALLOW}`]),
    [`${SWIFT} ${WEB}`, `${SWIFT} ${WEB}`, 'none', `${AGENT | SWIFT} ${ALLOW | WEB}`, `${AGENT | SWIFT} ${ALLOW | WEB}`]);
});

// A page with one service in it goes straight to that service's handler, unless that handler answers more of the page than the
// map gives it (GeoRAM's IO2, the mouse's IO1); a page with two goes through the table.
test('a page with one service goes straight to its handler', { skip }, () => {
  assert.deepEqual(run('tr-plus', ['direct 0 0', `direct ${MIDI} 0`, `direct ${SWIFT | REU} 0`, `direct ${KERNAL | SWIFT} 0`,
    `direct ${KERNAL | REU} 0`, `direct ${KERNAL | SWIFT | REU} 0`, `direct ${MOUSE} 0`, `direct ${GEORAM | MOUSE} 0`,
    `direct ${AGENT} 0`, `direct ${KREPL} 0`]),
  ['none / none', 'MIDI / none', 'SwiftLink / REU', 'table / TDrive KERNAL', 'TDrive KERNAL / table', 'table / table',
    'none / USB Mouse', 'GeoRAM / table', 'TDrive Agent / TDrive Agent', 'none / none']);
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
    assert.deepEqual(run(board, ['saved 255 255 255', 'saved 0 0 0', 'saved 0 2 0']), [`0 ${ALLOW | WEB | 3}`, '0 0', '0 0'],
      'unwritten bytes or bits past Debug');
    assert.deepEqual(run(board, ['saved 0 1 0']), [`${DEBUG} 0`], 'Debug lives in the second byte');
  }
  assert.deepEqual(run('tr-plus', [`saved ${KERNAL | AGENT} 0 0`, `saved ${KERNAL | KREPL} 0 0`]), ['0 0', '0 0']);
  assert.deepEqual(run('tr-plus', [`saved ${REU | KERNAL} 0 ${8 | WEB | SEQUENTIAL}`, `saved ${GEORAM} 0 0`]),
    [`${REU | KERNAL} ${WEB | SEQUENTIAL}`, `${GEORAM} 0`], 'cfg bits past the MIDI type and the browser are dropped');
  // the TR has only the agent, so it keeps that from a TR+ set
  assert.deepEqual(run('tr', [`saved ${KERNAL | AGENT} 0 0`]), [`${AGENT} 0`]);
  assert.deepEqual(run('tr', [`saved ${GEORAM | MOUSE} 0 ${ALLOW}`, `saved ${GEORAM | MOUSE} 0 0`, `saved ${REU} 0 0`]),
    [`${GEORAM | MOUSE} ${ALLOW}`, '0 0', '0 0'], 'an untested set runs only while untested sets are allowed');
});

test('USB Keyboard keeps its upstream number, and TDrive and Multi IO come after it', { skip }, () => {
  // upstream PR 124 puts USB Keyboard right after USB Mouse; a saved Special IO is a number, so nothing after it may move
  assert.deepEqual(run('tr-plus', ['num IOH_USBMouse', 'num IOH_UsbKbd', 'num IOH_TDrive', 'num IOH_TDriveAgent', 'num IOH_MultiIO']),
    ['11', '12', '13', '14', '15']);
  assert.deepEqual(run('tr', ['num IOH_USBMouse', 'num IOH_UsbKbd', 'num IOH_TDriveAgent', 'num IOH_MultiIO']), ['8', '9', '10', '11']);
  for (const board of ['tr', 'tr-plus']) assert.ok(!run(board, ['list']).includes('IOH_UsbKbd'), `${board}: the slot isn't in the a/A list`);
});
