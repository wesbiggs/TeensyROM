// SPDX-License-Identifier: MIT
// Runs the Settings menu from its committed header on the host 6502 with a mocked TeensyROM (settings-sim.mjs) and checks the
// Special IO rows on the TeensyROM General page: each setting prints next to its key, a switches Special IO On and Off and Off
// greys the rows but keeps them, h-o step a row, and the menu stays on its page, on the TR and the TR+.
import test from 'node:test';
import assert from 'node:assert/strict';
import { commandExists } from '../lib/toolchain.mjs';
import { SettingsSim } from './settings-sim.mjs';

const skip = !commandExists('c++') && 'c++ is not on PATH';

const field = (sim, row, col, width = 3) => sim.screen()[row].slice(col, col + width).padEnd(width);
const DRKGREY = 11;

function page(board) {
  const sim = new SettingsSim({ board });
  assert.equal(sim.start(), 'idle');
  assert.equal(sim.press('2'), 'idle');
  assert.match(sim.screen()[2], /Config: TeensyROM General/);
  return sim;
}

// rows 5-9, the settings at columns 14 and 34
const rows = (sim) => ({
  special: field(sim, 5, 14), midi: field(sim, 6, 14, 13), swift: field(sim, 7, 14), reu: field(sim, 8, 14),
  georam: field(sim, 9, 14), krepl: field(sim, 7, 34), tdrive: field(sim, 8, 34, 6), debug: field(sim, 9, 34), mouse: field(sim, 5, 34),
  untested: field(sim, 21, 29, 5),
});

test('the TR+ page: Special IO Off greys the rows and keeps them, and h-p step them while it is On', { skip }, () => {
  const sim = page('tr-plus');
  assert.match(sim.screen()[5], /^.a.Special IO:Off {2}.o.  USB Mouse:Off$/);
  assert.match(sim.screen()[7], /^.i. SwiftLink:Off {2}.l.Kernal Repl:Off$/);
  assert.equal(sim.color(6, 14), DRKGREY);
  assert.equal(sim.press('j'), 'idle');
  assert.equal(sim.mask, 0, 'nothing changes while Special IO is Off');
  assert.equal(sim.press('a'), 'idle');
  assert.ok(sim.on);
  assert.notEqual(sim.color(6, 14), DRKGREY);
  for (const k of ['j', 'm', 'o']) assert.equal(sim.press(k), 'idle');
  assert.deepEqual([sim.mask, sim.cfg, field(sim, 5, 34)], [4 | 32, 0, '-- '], 'the REU, the KERNAL and the mouse are untested');
  for (const k of ['p', 'l', 'o', 'h']) assert.equal(sim.press(k), 'idle');
  assert.deepEqual([sim.mask, sim.cfg], [4 | 16 | 32, 128]);
  assert.deepEqual(rows(sim), { special: 'On ', midi: '--           ', swift: '-- ', reu: 'On ', georam: '-- ', krepl: '-- ',
    tdrive: 'KERNAL', debug: 'Off', mouse: 'On ', untested: 'Allow' });
  assert.equal(sim.press('A'), 'idle');
  assert.ok(!sim.on);
  assert.deepEqual([sim.mask, field(sim, 8, 14), sim.color(8, 14)], [4 | 16 | 32, 'On ', DRKGREY]);
  assert.ok(!sim.log.some((l) => /scrolled|PLOT/.test(l)), sim.log.join('; '));
});

test('the TR page offers GeoRAM and the TDrive agent, not the REU, TDrive KERNAL or Kernal Replace', { skip }, () => {
  const sim = page('tr');
  assert.equal(sim.press('a'), 'idle');
  assert.deepEqual([field(sim, 8, 14), field(sim, 9, 14), field(sim, 7, 34)], ['-- ', 'Off', '-- ']);
  for (const k of ['j', 'l', 'k']) assert.equal(sim.press(k), 'idle');
  assert.equal(sim.mask, 8);
  assert.equal(field(sim, 9, 14), 'On ');
  for (const k of ['k', 'm']) assert.equal(sim.press(k), 'idle');
  assert.deepEqual([sim.mask, field(sim, 8, 34, 6)], [64, 'Agent ']);
});
