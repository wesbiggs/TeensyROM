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

// a picked set (EEPROM layout): one TDrive bit
const MIDI = 1, SWIFT = 2, REU = 4, GEORAM = 8, MOUSE = 16, TDRIVE = 32, DEBUG = 256, KREPL = 512, KBDOUT = 1024, LPEN = 4096, TCPU = 8192;
// a running set (IOS_Run): TDrive as its KERNAL or the agent
const KERNAL = 32, AGENT = 64;
const DATEL = 0, SEQUENTIAL = 1, PASSPORT = 2, NAMESOFT = 3;
const NOWEB = 8;        // cfg: SwiftLink without the browser
const TAGENT = 0x20;    // cfg: always run the TDrive agent
const TDMA = 0x40;      // cfg: TDrive KERNAL by DMA
const ALLOW = 0x8000;   // cfg: untested sets allowed
const SIZE = (v) => v << 8;   // cfg: REU / GeoRAM size
const TYPES = [DATEL, SEQUENTIAL, PASSPORT, NAMESOFT];
const ROW = { midi: 0, swift: 1, reu: 2, georam: 3, krepl: 4, tdrive: 5, debug: 6, mouse: 7, untested: 8, kbdout: 9, dma: 10, lightpen: 11, teensycpu: 12 };

const fits = (board, runMask, cfg = DATEL) => run(board, [`fits ${runMask} ${cfg}`])[0] === 'fits';
const possible = (board, mask, cfg = DATEL) => run(board, [`possible ${mask} ${cfg}`])[0] === 'yes';
const steps = (board, mask, cfg, row, n) => {
  const out = [];
  for (let i = 0; i < n; i++) {
    [mask, cfg] = run(board, [`steprow ${mask} ${cfg} ${row}`])[0].split(' ').map(Number);
    out.push(`${mask} ${cfg}`);
  }
  return out;
};
// steps with untested sets allowed, the cfg shown without that bit: what is possible, regardless of what has been tested
const stepsAny = (board, mask, cfg, row, n) =>
  steps(board, mask, cfg | ALLOW, row, n).map((l) => { const [m, c] = l.split(' ').map(Number); return `${m} ${c & ~ALLOW}`; });

// Wes's compatibility list (Dec 22 2026), as eepAdMultiIOMask1 values
const LISTED = [0x00, 0x01, 0x11, 0x21, 0x31, 0x02, 0x06, 0x12, 0x16, 0x22, 0x26, 0x32, 0x36, 0x04, 0x10, 0x14, 0x20, 0x24, 0x30,
  0x34, 0x08, 0x18];
const possibleFirstByte = (board, cfg) => {
  const out = [];
  for (let m = 0; m < 256; m++) if (possible(board, m, cfg)) out.push(m);
  return out;
};

test('the REU, Kernal Replace, TDrive KERNAL, the light pen and TeensyCPU are TR+ only; GeoRAM, Debug and the rest run on both', { skip }, () => {
  assert.deepEqual(run('tr-plus', ['board', 'runboard']),
    [String(MIDI | SWIFT | REU | GEORAM | MOUSE | TDRIVE | DEBUG | KREPL | KBDOUT | LPEN | TCPU),
      String(MIDI | SWIFT | REU | GEORAM | MOUSE | KERNAL | AGENT | DEBUG | KREPL | KBDOUT | LPEN | TCPU)]);
  assert.deepEqual(run('tr', ['board', 'runboard']),
    [String(MIDI | SWIFT | GEORAM | MOUSE | TDRIVE | DEBUG | KBDOUT), String(MIDI | SWIFT | GEORAM | MOUSE | AGENT | DEBUG | KBDOUT)]);
  for (const bit of [REU, KREPL, LPEN, TCPU]) assert.ok(!possible('tr', bit), `bit ${bit} on the TR`);
  assert.ok(!fits('tr', KERNAL), 'no TDrive KERNAL on the TR');
  for (const board of ['tr', 'tr-plus']) {
    for (const bit of [0x40, 0x80, 0x800, 0x4000]) assert.ok(!possible(board, bit), `reserved bit ${bit}`);
  }
});

test('TDrive is one bit: its KERNAL on a TR+, the agent when the cfg asks, beside Kernal Replace, or on the TR', { skip }, () => {
  assert.deepEqual(run('tr-plus', [`run ${TDRIVE} 0`, `run ${TDRIVE} ${TAGENT}`, `run ${TDRIVE | KREPL} 0`, `run ${SWIFT} ${TAGENT}`]),
    [String(KERNAL), String(AGENT), String(AGENT | KREPL), String(SWIFT)]);
  assert.deepEqual(run('tr', [`run ${TDRIVE} 0`, `run ${TDRIVE | MIDI} ${TAGENT}`]), [String(AGENT), String(AGENT | MIDI)]);
});

test('every service runs on its own, MIDI as each type', { skip }, () => {
  for (const bit of [SWIFT, REU, GEORAM, MOUSE, TDRIVE, KREPL, DEBUG, KBDOUT]) assert.ok(possible('tr-plus', bit), `bit ${bit}`);
  assert.ok(possible('tr-plus', TDRIVE, TAGENT));
  for (const bit of [SWIFT, GEORAM, MOUSE, TDRIVE, DEBUG, KBDOUT]) assert.ok(possible('tr', bit), `bit ${bit}`);
  for (const type of TYPES) {
    assert.ok(possible('tr-plus', MIDI, type));
    assert.ok(possible('tr', MIDI, type));
  }
});

// Every listed set fits the IO map of the Multi IO layout, whichever way TDrive runs.
test('possible sets are the compatibility list', { skip }, () => {
  const sorted = (l) => [...l].sort((a, b) => a - b);
  assert.deepEqual(possibleFirstByte('tr-plus', DATEL), sorted(LISTED));
  assert.deepEqual(possibleFirstByte('tr-plus', PASSPORT | TAGENT), sorted(LISTED), 'the agent leaves $DE00-$DE09 and $DF00-$DF3F free');
  const tr = LISTED.filter((m) => !(m & REU));
  assert.deepEqual(possibleFirstByte('tr', DATEL), sorted(tr));
  assert.deepEqual(possibleFirstByte('tr', PASSPORT), sorted(tr));
});

test('sets off the list stay apart even where the map would hold them', { skip }, () => {
  for (const type of TYPES) assert.ok(!possible('tr-plus', MIDI | REU, type), 'MIDI and the REU both drive the IRQ');
  assert.ok(fits('tr-plus', MIDI | SWIFT, PASSPORT) && !possible('tr-plus', MIDI | SWIFT, PASSPORT),
    'Passport MIDI and SwiftLink: the map holds them, the list leaves them out');
  assert.ok(!possible('tr', GEORAM | SWIFT), 'GeoRAM fills IO1');
  assert.ok(!possible('tr-plus', GEORAM | REU), 'GeoRAM and the REU both take the RAM banks');
  assert.ok(!possible('tr-plus', GEORAM | TDRIVE), 'GeoRAM and TDrive both want $DF80-$DFFF');
  assert.ok(!fits('tr-plus', KERNAL | AGENT), 'one TDrive at a time');
  assert.ok(!fits('tr-plus', KERNAL | KREPL), 'TDrive KERNAL and Kernal Replace both own the bus snoop');
  assert.ok(possible('tr-plus', KREPL | REU | SWIFT), 'Kernal Replace shares the snoop with the REU, and answers no register');
  assert.ok(possible('tr-plus', KREPL | TDRIVE), 'beside Kernal Replace, TDrive runs as the agent');
  assert.ok(possible('tr-plus', KREPL | TDRIVE | REU), 'and the agent\'s mailbox at $DF40 leaves the REU\'s registers alone');
});

test('Debug runs beside any set: it answers no register and holds nothing', { skip }, () => {
  for (const board of ['tr', 'tr-plus']) {
    const all = run(board, ['fitting 0'])[0].split(' ').map(Number);
    for (const m of all.filter((m) => !(m & DEBUG))) assert.ok(all.includes(m | DEBUG), `${board} set ${m} with Debug`);
    for (const m of possibleFirstByte(board, DATEL)) assert.ok(possible(board, m | DEBUG), `${board} picked set ${m} with Debug`);
  }
});

test('with untested sets allowed, each row steps through its settings, skipping those that do not fit, and back to Off', { skip }, () => {
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.midi, 5), ['1 0', '1 1', '1 2', '1 3', '0 3']);
  assert.deepEqual(stepsAny('tr-plus', SWIFT, 0, ROW.midi, 1), [`${SWIFT} 0`], 'no MIDI beside SwiftLink');
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.reu, 2), [`${REU} 0`, '0 0'], 'the REU is On or Off');
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.swift, 3), [`${SWIFT} ${NOWEB}`, `${SWIFT} 0`, '0 0'],
    'SwiftLink: On (a terminal), Web (with the browser), Off');
  assert.deepEqual(stepsAny('tr', TDRIVE, PASSPORT, ROW.swift, 2), [`${TDRIVE | SWIFT} ${PASSPORT | NOWEB}`, `${TDRIVE | SWIFT} ${PASSPORT}`],
    'the browser bit leaves the MIDI type alone');
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.tdrive, 3), [`${TDRIVE} 0`, `${TDRIVE} ${TAGENT}`, `0 ${TAGENT}`],
    'TDrive: Auto, Agent, Off (which keeps the agent choice for next time)');
  assert.deepEqual(stepsAny('tr-plus', KREPL, 0, ROW.tdrive, 2), [`${KREPL | TDRIVE} 0`, `${KREPL | TDRIVE} ${TAGENT}`],
    'beside Kernal Replace both run the agent');
  assert.deepEqual(stepsAny('tr-plus', TDRIVE, 0, ROW.krepl, 1), [`${TDRIVE | KREPL} 0`], 'Kernal Replace turns TDrive into the agent');
  assert.deepEqual(stepsAny('tr-plus', REU | TDRIVE, 0, ROW.krepl, 1), [`${REU | TDRIVE | KREPL} 0`], 'beside the REU too');
  assert.deepEqual(stepsAny('tr-plus', REU, 0, ROW.georam, 1), [`${REU} 0`], 'GeoRAM cannot join the REU');
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.georam, 2), [`${GEORAM} 0`, '0 0'], 'GeoRAM on the TR+');
  assert.deepEqual(stepsAny('tr', 0, 0, ROW.tdrive, 2), [`${TDRIVE} 0`, '0 0'], 'the TR: Agent or Off');
  assert.deepEqual(stepsAny('tr', 0, 0, ROW.reu, 1), ['0 0'], 'the TR: no REU');
  assert.deepEqual(stepsAny('tr-plus', MIDI | TDRIVE, DATEL, ROW.debug, 2), [`${MIDI | TDRIVE | DEBUG} ${DATEL}`, `${MIDI | TDRIVE} ${DATEL}`]);
  for (const board of ['tr', 'tr-plus']) {
    assert.deepEqual(stepsAny(board, 0, 0, ROW.kbdout, 2), [`${KBDOUT} 0`, '0 0'], 'USB Keyboard Out (q) is On or Off');
    assert.deepEqual(stepsAny(board, SWIFT | MOUSE, NOWEB, ROW.kbdout, 1), [`${SWIFT | MOUSE | KBDOUT} ${NOWEB}`],
      'and runs beside a set: it takes IO2 $0B-$0E, in the REU\'s repeats');
  }
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.dma, 2), [`0 ${TDMA}`, '0 0'], 'TDrive DMA (t): a cfg bit, Off or On');
  assert.deepEqual(stepsAny('tr-plus', TDRIVE | SWIFT, NOWEB, ROW.dma, 1), [`${TDRIVE | SWIFT} ${NOWEB | TDMA}`], 'and leaves the set alone');
  assert.deepEqual(stepsAny('tr', 0, 0, ROW.dma, 1), ['0 0'], 'the TR has no TDrive KERNAL');
  assert.deepEqual(run('tr-plus', [`saved ${TDRIVE} 0 ${TDMA} 0`]), [`${TDRIVE} ${TDMA}`], 'the DMA bit is saved in Cfg1');
  assert.deepEqual(stepsAny('tr-plus', 0, 0, 13, 1), ['0 0'], 'no row past v');
});

test('only sets run on hardware are offered, unless untested ones are allowed', { skip }, () => {
  assert.deepEqual(run('tr-plus', [`status 0 0`, `status ${SWIFT} 0`, `status ${TDRIVE | SWIFT} 0`, `status ${TDRIVE | SWIFT | REU} 0`,
    `status ${TDRIVE | REU} 0`, `status ${TDRIVE | SWIFT | DEBUG} 0`, `status ${SWIFT | REU} 0`, `status ${TDRIVE | SWIFT} ${TAGENT}`,
    `status ${MIDI | SWIFT} ${PASSPORT}`]),
  ['3', '3', '3', '3', '3', '3', '1', '1', '0'], 'none or one service, the listed running sets (Debug aside) are tested');
  assert.deepEqual(run('tr', [`status ${TDRIVE} 0`, `status ${TDRIVE | SWIFT} 0`]), ['3', '1'], 'the TR lists single services only');
  assert.deepEqual(steps('tr-plus', TDRIVE | SWIFT, 0, ROW.reu, 2), [`${TDRIVE | SWIFT | REU} 0`, `${TDRIVE | SWIFT} 0`]);
  assert.deepEqual(steps('tr-plus', SWIFT, 0, ROW.reu, 1), [`${SWIFT} 0`], 'SwiftLink + REU alone is untested');
  assert.deepEqual(steps('tr-plus', SWIFT, ALLOW, ROW.reu, 1), [`${SWIFT | REU} ${ALLOW}`]);
  assert.deepEqual(steps('tr-plus', TDRIVE | SWIFT | REU, 0, ROW.tdrive, 1), [`${TDRIVE | SWIFT | REU} 0`],
    'TDrive stays: the agent beside SwiftLink and the REU is untested, and so is the pair without TDrive');
  assert.deepEqual(steps('tr-plus', 0, 0, ROW.untested, 2), [`0 ${ALLOW}`, '0 0']);
  assert.deepEqual(steps('tr-plus', TDRIVE | SWIFT, ALLOW | PASSPORT, ROW.untested, 1), [`${TDRIVE | SWIFT} ${PASSPORT}`],
    'hiding untested sets keeps a tested one');
  assert.deepEqual(steps('tr-plus', SWIFT | REU, ALLOW | NOWEB, ROW.untested, 1), [`0 ${NOWEB}`], 'and clears an untested one');
  assert.deepEqual(run('tr-plus', [`saved ${SWIFT | REU} 0 0 0`, `saved ${SWIFT | REU} 0 0 128`]), ['0 0', `${SWIFT | REU} ${ALLOW}`],
    'the allow bit sits in the top of the second cfg byte');
});

test('the USB Light Pen runs beside any set but SwiftLink, the mouse and GeoRAM, on the TR+', { skip }, () => {
  assert.ok(possible('tr-plus', LPEN), 'alone');
  for (const m of [MIDI, REU, MIDI | DEBUG, REU | KREPL]) assert.ok(possible('tr-plus', m | LPEN, ALLOW), `beside ${m}`);
  for (const m of [SWIFT, MOUSE, GEORAM, GEORAM | MOUSE, SWIFT | REU]) assert.ok(!possible('tr-plus', m | LPEN, ALLOW), `not beside ${m}`);
  assert.deepEqual(run('tr-plus', [`status ${LPEN} 0`, `status ${LPEN | REU} 0`]), ['3', '1'], 'alone it is tested; beside the REU it is not yet');
  assert.deepEqual(steps('tr-plus', 0, 0, ROW.lightpen, 2), [`${LPEN} 0`, '0 0']);
  assert.deepEqual(steps('tr-plus', SWIFT, 0, ROW.lightpen, 1), [`${SWIFT} 0`], 'skipped beside SwiftLink');
  assert.deepEqual(run('tr-plus', [`saved 0 ${LPEN >> 8} 0 0`]), [`${LPEN} 0`]);
  assert.deepEqual(run('tr', [`saved 0 ${LPEN >> 8} 0 0`]), ['0 0'], 'the TR: no light pen');
});

test('TeensyCPU runs only beside TDrive KERNAL, alone or with the REU, in place of the set', { skip }, () => {
  assert.ok(possible('tr-plus', TDRIVE | TCPU), 'with TDrive KERNAL');
  assert.ok(possible('tr-plus', TDRIVE | TCPU | REU, ALLOW), 'and the REU, whose registers it answers itself');
  assert.deepEqual(run('tr-plus', [`status ${TDRIVE | TCPU | REU} 0`]), ['1'], 'not yet run on hardware');
  assert.deepEqual(steps('tr-plus', TDRIVE | REU, ALLOW, ROW.teensycpu, 2), [`${TDRIVE | REU | TCPU} ${ALLOW}`, `${TDRIVE | REU} ${ALLOW}`]);
  for (const m of [TCPU, TDRIVE | TCPU | SWIFT, TDRIVE | TCPU | SWIFT | REU, TDRIVE | TCPU | MOUSE, TDRIVE | TCPU | DEBUG, TDRIVE | TCPU | KREPL])
    assert.ok(!possible('tr-plus', m, ALLOW), `not ${m}`);
  assert.ok(!possible('tr-plus', TDRIVE | TCPU, TAGENT), 'not beside the agent');
  assert.deepEqual(run('tr-plus', [`status ${TDRIVE | TCPU} 0`]), ['3'], 'the TeensyCPU Special IO ran this set');
  assert.deepEqual(steps('tr-plus', TDRIVE, 0, ROW.teensycpu, 2), [`${TDRIVE | TCPU} 0`, `${TDRIVE} 0`]);
  assert.deepEqual(steps('tr-plus', TDRIVE | SWIFT, 0, ROW.teensycpu, 1), [`${TDRIVE | SWIFT} 0`], 'beside SwiftLink it is skipped');
  assert.deepEqual(steps('tr-plus', TDRIVE | TCPU, 0, ROW.tdrive, 1), [`${TDRIVE | TCPU} 0`], 'TDrive stays while TeensyCPU is on');
  assert.deepEqual(stepsAny('tr', TDRIVE, 0, ROW.teensycpu, 1), [`${TDRIVE} 0`], 'the TR: no TeensyCPU');
  assert.deepEqual(run('tr-plus', [`saved ${TDRIVE} ${TCPU >> 8} 0 0`, `saved 0 ${TCPU >> 8} 0 0`]), [`${TDRIVE | TCPU} 0`, '0 0']);
  assert.deepEqual(run('tr-plus', [`desc ${KERNAL | TCPU} 0`]), ['54 52 20 20 00 00'], 'the descriptor shows it in Mask2');
});

test('the settings fields: Special IO On / Off, then each row in row order, each a fixed width', { skip }, () => {
  const size = Number(run('tr-plus', ['describesize'])[0]);
  const widths = [3, 13, 3, 3, 3, 3, 6, 3, 3, 5, 3, 3, 3, 3];
  const parse = (line) => {
    const fields = [...line.matchAll(/"([^"]*)"/g)].map((m) => m[1]);
    assert.equal(Number(line.split(' ').at(-1)), size, 'the fields fill IOS_DescribeSize');
    assert.deepEqual(fields.map((f) => f.length), widths);
    return fields.map((f) => f.trimEnd());
  };
  //                                                          a      b MIDI          c SwiftLink  d REU  e GeoRAM  g KRepl  h TDrive  i Debug  f Mouse  r untested  q KbdOut  t DMA  u Light Pen  v TeensyCPU
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${TDRIVE | SWIFT} ${PASSPORT}`])[0]),
    ['On', '--', 'Web', 'Off', '--', '--', 'Auto', 'Off', '--', 'Hide', '--', 'Off', '--', '--'], 'beside a tested pair, only the REU and Debug keep it tested');
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${TDRIVE | SWIFT} ${PASSPORT | ALLOW}`])[0]),
    ['On', '--', 'Web', 'Off', '--', 'Off', 'Auto', 'Off', 'Off', 'Allow', 'Off', 'Off', '--', '--']);
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${MIDI | MOUSE | TDRIVE} ${PASSPORT | ALLOW}`])[0]),
    ['On', 'Passport/Sent', '--', '--', '--', 'Off', 'Auto', 'Off', 'On', 'Allow', 'Off', 'Off', '--', '--'], 'beside Kernal Replace the agent leaves Passport\'s registers alone');
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${REU | KREPL | DEBUG} ${DATEL | ALLOW}`])[0]),
    ['On', '--', 'Off', 'On', '--', 'On', 'Off', 'On', 'Off', 'Allow', 'Off', 'Off', 'Off', '--'], 'beside the REU and Kernal Replace, TDrive as the agent');
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${TDRIVE} 0`])[0]).at(-1), 'Off', 'beside TDrive KERNAL alone TeensyCPU can run');
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${SWIFT} ${NOWEB}`])[0])[2], 'On');
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${TDRIVE} ${TAGENT}`])[0])[6], 'Agent');
  assert.deepEqual(parse(run('tr', [`describe 0 ${TDRIVE} ${NAMESOFT}`])[0]),
    ['Off', '--', '--', '--', '--', '--', 'Agent', 'Off', '--', 'Hide', '--', '--', '--', '--']);
});

test('the settings page prints the fourteen fields where they fit on the line', { skip }, () => {
  const asm = fs.readFileSync(path.join(import.meta.dirname, '..', '..', 'C64', 'SettingsMenu', 'source', 'Pg_TRSettings.asm'),
    'utf8');
  const calls = [...asm.matchAll(/^(?:\+)?\s*\+MultiIOField\s+(\d+),\s*(\d+)/gm)].map((m) => [Number(m[1]), Number(m[2])]);
  const widths = [3, 13, 3, 3, 3, 3, 6, 3, 3, 5, 3, 3, 3, 3];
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
    assert.deepEqual(run(board, ['step IOH_None IOH_Swiftlink', 'step IOH_MultiIO IOH_TeensyROM', 'step IOH_MultiIO IOH_EasyFlash',
      'step IOH_None IOH_None']), ['IOH_MultiIO', 'IOH_None', 'IOH_None', 'IOH_None']);
  }
  assert.deepEqual(run('tr-plus', ['step IOH_USBMouse IOH_UsbKbd', 'step IOH_UsbKbd IOH_MultiIO', 'step IOH_MultiIO IOH_EasyFlash']),
    ['IOH_MultiIO', 'IOH_MultiIO', 'IOH_None']);
});

test('menu programs have sets that fit on their own', { skip }, () => {
  const sets = ['MIO_SwiftLink', 'MIO_USBMouse', 'MIO_REU', 'MIO_MIDIDatel', 'MIO_MIDISequential', 'MIO_MIDIPassport', 'MIO_TDrive',
    'MIO_SwiftLinkTDrive'];
  assert.deepEqual(run('tr-plus', sets.map((s) => `menuset ${s}`)),
    [`${SWIFT} 0`, `${MOUSE} 0`, `${REU} 0`, `${MIDI} ${DATEL}`, `${MIDI} ${SEQUENTIAL}`, `${MIDI} ${PASSPORT}`, `${TDRIVE} 0`,
      `${SWIFT | TDRIVE} 0`]);
  assert.deepEqual(run('tr', ['menuset MIO_TDrive', 'menuset MIO_REU']), [`${TDRIVE} 0`, '0 0']);
  for (const board of ['tr', 'tr-plus']) {
    for (const line of run(board, sets.map((s) => `menuset ${s}`)).filter((l) => l !== '0 0')) {
      const [mask, cfg] = line.split(' ').map(Number);
      assert.ok(possible(board, mask, cfg), `${board} ${line}`);
    }
  }
});

// Programs the menu pairs with a set keep the default set's TDrive, Kernal Replace and Debug, and a terminal the default REU too
// (IOSMenuSets); the REU tests run exactly their set. A merge that isn't allowed (not possible, or untested while those are
// hidden) runs the program's own set, or that without its TDrive.
test('menu programs run their row of IOSMenuSets under the default set', { skip }, () => {
  assert.deepEqual(run('tr-plus', [
    `launch ${TDRIVE | REU} MIO_SwiftLink ${NOWEB}`, `launch ${TDRIVE | SWIFT | REU} MIO_REU 0`, `launch ${TDRIVE} MIO_MIDIPassport 0`,
    `launch ${KREPL} MIO_TDrive 0`, `launch ${TDRIVE | MOUSE} MIO_TDrive ${NOWEB}`, `launch ${TDRIVE | DEBUG} MIO_TDrive ${TAGENT}`,
  ]), [`${TDRIVE | SWIFT | REU} 0`, `${REU} 0`, `${MIDI} ${PASSPORT}`, `${TDRIVE} 0`, `${TDRIVE | MOUSE} ${NOWEB}`,
    `${TDRIVE | DEBUG} ${TAGENT}`], 'a SwiftLink program gets the browser; the rest as listed');
  // with untested sets allowed, whatever is possible
  assert.deepEqual(run('tr-plus', [
    `launch ${TDRIVE} MIO_MIDIPassport ${ALLOW}`, `launch ${TDRIVE} MIO_MIDIPassport ${ALLOW | TAGENT}`,
    `launch ${TDRIVE | MIDI} MIO_SwiftLink ${ALLOW | PASSPORT | TAGENT}`,
    `launch ${KREPL | DEBUG | GEORAM} MIO_MIDIDatel ${ALLOW | NOWEB | SEQUENTIAL}`, `launch ${KREPL} MIO_TDrive ${ALLOW}`,
  ]), [`${TDRIVE | MIDI} ${ALLOW | PASSPORT}`, `${TDRIVE | MIDI} ${ALLOW | TAGENT | PASSPORT}`, `${TDRIVE | SWIFT} ${ALLOW | TAGENT | PASSPORT}`,
    `${KREPL | DEBUG | MIDI} ${ALLOW | NOWEB | DATEL}`, `${KREPL | TDRIVE} ${ALLOW}`]);
  // CCGMS: SwiftLink with TDrive, which replaces the default's
  assert.deepEqual(run('tr-plus', [`launch 0 MIO_SwiftLinkTDrive 0`, `launch ${REU} MIO_SwiftLinkTDrive 0`,
    `launch ${KREPL} MIO_SwiftLinkTDrive 0`]),
    [`${SWIFT | TDRIVE} 0`, `${SWIFT | TDRIVE | REU} 0`, `${SWIFT | TDRIVE} 0`]);
  // the TR has tested single services only, so its SwiftLink programs run SwiftLink alone unless untested sets are allowed
  assert.deepEqual(run('tr', [`launch ${TDRIVE} MIO_SwiftLink 0`, 'launch 0 MIO_SwiftLinkTDrive 0', 'launch 0 MIO_REU 0',
    `launch ${TDRIVE} MIO_SwiftLink ${ALLOW}`, `launch 0 MIO_SwiftLinkTDrive ${ALLOW}`]),
    [`${SWIFT} 0`, `${SWIFT} 0`, 'none', `${TDRIVE | SWIFT} ${ALLOW}`, `${TDRIVE | SWIFT} ${ALLOW}`]);
});

test('the saved size is the REU or GeoRAM\'s largest, up to what the board allows', { skip }, () => {
  assert.deepEqual(run('tr-plus', ['rambanks 0 64', `rambanks ${SIZE(7)} 64`, `rambanks ${SIZE(8)} 64`, `rambanks ${SIZE(9)} 64`,
    `rambanks ${SIZE(14)} 64`, `rambanks ${SIZE(3)} 64`]), ['64', '16', '32', '64', '64', '64'],
  'autosize, 128 KB, 256 KB, 512 KB, 16 MB (capped), an unused value');
});

// A page with one service in it goes straight to that service's handler, unless that handler answers more of the page than the
// map gives it (GeoRAM's IO2, the mouse's IO1); a page with two goes through the table. (Running sets.)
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
  const desc = sourceHex('IO_Handlers/IOServices.h', 'IOS_DescBase');
  assert.deepEqual(set.filter((r) => r.service === 'REU'), [{ page: 'IO2', lo: 0, hi: desc - 1, service: 'REU' },
    { page: 'IO2', lo: desc + 8, hi: win - 1, service: 'REU' }], 'the REU\'s repeats leave the descriptor and the mailbox alone');
  // the descriptor and the command mailbox after it (IOMailbox.h), whatever the set: IO2 $38-$3D, then $3E-$3F
  for (const [board, s] of [['tr-plus', 0], ['tr-plus', KERNAL | SWIFT | REU], ['tr', AGENT | MOUSE], ['tr-plus', GEORAM | MOUSE]]) {
    assert.deepEqual(runs(board, s).filter((r) => r.service === 'Descriptor'), [{ page: 'IO2', lo: desc, hi: desc + 7, service: 'Descriptor' }], `set ${s}`);
  }
  assert.equal(first(runs('tr', AGENT), 'TDrive Agent', 'IO1'), agent);
  const agentSet = runs('tr', AGENT | MIDI, PASSPORT);
  assert.deepEqual(agentSet.filter((r) => r.service === 'TDrive Agent'), [{ page: 'IO1', lo: agent, hi: 0xff, service: 'TDrive Agent' },
    { page: 'IO2', lo: sourceHex('tdrive/td_agent.h', 'TD_AgentRegs'), hi: sourceHex('tdrive/td_agent.h', 'TD_AgentRegs') + 7, service: 'TDrive Agent' },
    { page: 'IO2', lo: win, hi: 0xff, service: 'TDrive Agent' }]);
  // USB Keyboard Out at IO2 $0B-$0E (Wes, Dec 23 2026), just past the REU's registers, in its repeats, clear of SwiftLink's IO1
  const kbd = runs('tr-plus', KBDOUT | SWIFT | REU);
  assert.deepEqual(kbd.filter((r) => r.service === 'USB Kbd Out'), [{ page: 'IO2', lo: 0x0b, hi: 0x0e, service: 'USB Kbd Out' }]);
  assert.ok(kbd.filter((r) => r.service === 'REU').every((r) => r.hi < 0x0b || r.lo > 0x0e), 'the REU repeats around it');
  assert.deepEqual(run('tr-plus', [`direct ${KBDOUT} 0`]), ['none / USB Kbd Out'], 'alone it takes IO2 directly, after the descriptor');
  // the mouse alone, in its own page of the layout wherever it runs: its eight registers, ID at $DF33
  const mouseBase = sourceHex('IO_Handlers/IOServices.h', 'IOS_MouseBase');
  for (const set of [REU | MOUSE, SWIFT | MOUSE, AGENT | MOUSE | SWIFT | REU, GEORAM | MOUSE]) {
    assert.deepEqual(runs('tr-plus', set).filter((r) => r.service === 'USB Mouse'), [{ page: 'IO2', lo: mouseBase, hi: mouseBase + 7, service: 'USB Mouse' }], `set ${set}`);
  }
});

test('the descriptor reads TR, then the running set in the EEPROM layout, with TDrive as it runs', { skip }, () => {
  const hex = (...b) => b.map((x) => x.toString(16).toUpperCase().padStart(2, '0')).join(' ');
  assert.deepEqual(run('tr-plus', [`desc 0 0`]), [hex(0x54, 0x52, 0, 0, 0, 0)], 'no services: TR and zeros');
  assert.deepEqual(run('tr-plus', [`desc ${KERNAL | SWIFT | REU} ${NOWEB | SIZE(9)}`]),
    [hex(0x54, 0x52, KERNAL | SWIFT | REU, 0, NOWEB, SIZE(9) >> 8)], 'TDrive KERNAL: Mask1 $20, Cfg1 $20 clear');
  assert.deepEqual(run('tr-plus', [`desc ${KERNAL} ${TAGENT}`]), [hex(0x54, 0x52, 0x20, 0, 0, 0)], 'a saved Agent bit that did not run is cleared');
  assert.deepEqual(run('tr', [`desc ${AGENT | MOUSE} 0`]), [hex(0x54, 0x52, 0x20 | MOUSE, 0, TAGENT, 0)],
    'the agent shows as TDrive with Cfg1 $20 (Auto on the TR), not as the running set\'s bit 6');
  assert.deepEqual(run('tr-plus', [`desc ${AGENT | KREPL} ${ALLOW}`]), [hex(0x54, 0x52, 0x20, KREPL >> 8, TAGENT, ALLOW >> 8)], 'Mask2 and Cfg2 in the high bytes');
  assert.deepEqual(run('tr-plus', [`desc ${SWIFT} ${TAGENT}`]), [hex(0x54, 0x52, SWIFT, 0, TAGENT, 0)], 'without TDrive, Cfg1 as saved');
});

test('saved bytes that were never written, from another layout, or a set that cannot run here, run nothing', { skip }, () => {
  for (const board of ['tr', 'tr-plus']) {
    assert.deepEqual(run(board, ['saved 255 255 255 255', 'saved 0 0 0 0', 'saved 0 8 0 0', 'saved 64 0 0 0']),
      [`0 ${NOWEB | TAGENT | 0x40 | ALLOW}`, '0 0', '0 0', '0 0'],
      'unwritten bytes or reserved bits; a reserved MIDI type and an unused size read as none');
    assert.deepEqual(run(board, ['saved 0 1 0 0']), [`${DEBUG} 0`], 'Debug lives in the second byte');
    assert.deepEqual(run(board, [`saved ${MIDI} 0 4 0`, `saved ${MIDI} 0 ${0x18 | SEQUENTIAL} 0`]),
      [`${MIDI} 0`, `${MIDI} ${NOWEB | SEQUENTIAL}`], 'a reserved MIDI type is Datel; reserved SwiftLink bits are dropped');
  }
  assert.deepEqual(run('tr-plus', [`saved 0 2 0 0`, `saved ${0x20 | 0x40} 0 0 0`, `saved ${0x20 | 0x80} 0 0 0`]),
    [`${KREPL} 0`, '0 0', '0 0'], 'Kernal Replace in the second byte; the old layout\'s TDrive Agent and Kernal Replace bits run nothing');
  assert.deepEqual(run('tr-plus', [`saved ${REU} 0 0 7`, `saved ${REU} 0 0 3`, `saved ${REU} 0 0 ${0x80 | 14}`, `saved ${GEORAM} 0 0 0`]),
    [`${REU} ${SIZE(7)}`, `${REU} 0`, `${REU} ${ALLOW | SIZE(14)}`, `${GEORAM} 0`], 'sizes 7-14 are kept, 1-6 read as autosize');
  assert.deepEqual(run('tr', [`saved ${TDRIVE} 0 0 0`, 'saved 0 2 0 0']), [`${TDRIVE} 0`, '0 0'], 'the TR: TDrive as the agent; no Kernal Replace');
  assert.deepEqual(run('tr', [`saved ${GEORAM | MOUSE} 0 0 128`, `saved ${GEORAM | MOUSE} 0 0 0`, `saved ${REU} 0 0 0`]),
    [`${GEORAM | MOUSE} ${ALLOW}`, '0 0', '0 0'], 'an untested set runs only while untested sets are allowed');
});

test('USB Keyboard keeps its upstream number, then Multi IO; TDrive has no Special IO of its own', { skip }, () => {
  // upstream PR 124 puts USB Keyboard right after USB Mouse; a saved Special IO is a number, so nothing after it may move. Upstream's
  // Swift-Turbo No Web (after SwiftLink) moved them all up one, with eepSettingsVer 0x6416 to reset the saved numbers. TDrive runs
  // only as a Multi IO service, so the menu's own handlers come straight after Multi IO
  // TR+: the USB Light Pen's handler comes after Multi IO (Light Pen Setup and the light pen games launch it alone), then
  // TeensyCPU's, which Multi IO hands a set with TeensyCPU in it to (MultiIO_Remap)
  assert.deepEqual(run('tr-plus', ['num IOH_USBMouse', 'num IOH_UsbKbd', 'num IOH_MultiIO', 'num IOH_LightPen', 'num IOH_TeensyCPU', 'num IOH_TeensyROM']),
    ['12', '13', '14', '15', '16', '17']);
  assert.deepEqual(run('tr', ['num IOH_USBMouse', 'num IOH_UsbKbd', 'num IOH_MultiIO', 'num IOH_TeensyROM']), ['9', '10', '11', '12']);
  for (const board of ['tr', 'tr-plus']) assert.ok(!run(board, ['list']).includes('IOH_UsbKbd'), `${board}: the slot isn't in the a/A list`);
});
