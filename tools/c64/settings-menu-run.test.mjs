// SPDX-License-Identifier: MIT
// Runs the Settings menu from its committed header on the host 6502 with a mocked TeensyROM (settings-sim.mjs) and checks the
// Multi IO switches on the TeensyROM General page: each state prints next to its key, a switch shows the new set, and the
// menu stays on its page, on the TR and the TR+.
import test from 'node:test';
import assert from 'node:assert/strict';
import { commandExists } from '../lib/toolchain.mjs';
import { SettingsSim } from './settings-sim.mjs';

const skip = !commandExists('c++') && 'c++ is not on PATH';

const field = (sim, row, col, width = 3) => sim.screen()[row].slice(col, col + width).padEnd(width);

function page(board) {
  const sim = new SettingsSim({ board });
  assert.equal(sim.start(), 'idle');
  assert.equal(sim.press('2'), 'idle');
  assert.match(sim.screen()[2], /Config: TeensyROM General/);
  return sim;
}

test('the TR+ page shows the set, and h-o switch it', { skip }, () => {
  const sim = page('tr-plus');
  assert.deepEqual([field(sim, 6, 15), field(sim, 8, 15), field(sim, 9, 15), field(sim, 7, 36)], ['Off', 'Off', '-- ', 'Off']);
  assert.equal(field(sim, 9, 27, 10), 'Datel/Siel');
  for (const k of ['j', 'l', 'm']) assert.equal(sim.press(k), 'idle');
  assert.equal(sim.mask, 4 | 16 | 32);
  assert.match(sim.screen()[5], /Special IO: Multi IO/);
  assert.deepEqual([field(sim, 8, 15), field(sim, 6, 36), field(sim, 7, 36), field(sim, 7, 15), field(sim, 8, 36)],
    ['On ', 'On ', 'On ', '-- ', '-- ']);
  assert.equal(sim.press('o'), 'idle');
  assert.equal(field(sim, 9, 27, 10), 'Sequential');
  assert.ok(!sim.log.some((l) => /scrolled|PLOT/.test(l)), sim.log.join('; '));
});

test('the TR page offers GeoRAM, not the REU or TDrive KERNAL', { skip }, () => {
  const sim = page('tr');
  assert.deepEqual([field(sim, 8, 15), field(sim, 9, 15), field(sim, 7, 36)], ['-- ', 'Off', '-- ']);
  assert.equal(sim.press('k'), 'idle');
  assert.equal(sim.mask, 8);
  assert.equal(field(sim, 9, 15), 'On ');
});
