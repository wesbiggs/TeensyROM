// SPDX-License-Identifier: MIT
// Runs the Settings menu from its committed header on the host 6502 with a mocked TeensyROM (settings-sim.mjs) and checks the
// Special IO rows on the TeensyROM General page: each setting prints next to its key, a switches Special IO On and Off and Off
// greys the rows but keeps them, h-p, u and d step a row, and the menu stays on its page, on the TR and the TR+.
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

// rows 5-9, the settings at columns 14 and 34, then u, p and d at column 29
const rows = (sim) => ({
  special: field(sim, 5, 14), midi: field(sim, 6, 14, 13), swift: field(sim, 7, 14), reu: field(sim, 8, 14),
  georam: field(sim, 9, 14), krepl: field(sim, 7, 34), tdrive: field(sim, 8, 34, 6), debug: field(sim, 9, 34), mouse: field(sim, 5, 34),
  kbdout: field(sim, 14, 29), untested: field(sim, 15, 29, 5), dma: field(sim, 17, 29),
});

test('the TR+ page: Special IO Off greys the rows and keeps them, and h-p step them while it is On', { skip }, () => {
  const sim = page('tr-plus');
  assert.match(sim.screen()[5], /^.a.Special IO:Off .o.USB Mouse In:Off$/);
  assert.match(sim.screen()[7], /^.i. SwiftLink:Off .l. Kernal Repl:Off$/);
  assert.match(sim.screen()[8], /^.j.       REU:Off .m.      TDrive:Off/);
  assert.match(sim.screen()[14], /^ {4}.u. {4}USB Keyboard Out: Off$/);
  assert.match(sim.screen()[15], /^ {4}.p.  Untested IO combos: Hide$/);
  assert.equal(sim.color(6, 14), DRKGREY);
  assert.equal(sim.press('j'), 'idle');
  assert.equal(sim.mask, 0, 'nothing changes while Special IO is Off');
  assert.equal(sim.press('a'), 'idle');
  assert.ok(sim.on);
  assert.notEqual(sim.color(6, 14), DRKGREY);
  for (const k of ['j', 'm', 'o', 'u']) assert.equal(sim.press(k), 'idle');
  assert.deepEqual([sim.mask, sim.cfg, field(sim, 5, 34), field(sim, 14, 29)], [4 | 32, 0, '-- ', '-- '],
    'the REU, the KERNAL, and the mouse or USB Keyboard Out beside them, are untested');
  for (const k of ['p', 'l', 'o', 'h']) assert.equal(sim.press(k), 'idle');
  assert.deepEqual([sim.mask, sim.cfg], [4 | 16 | 32 | 512, 0x8000], 'untested sets allowed (the top bit of the second cfg byte): Kernal Replace and the mouse join');
  assert.deepEqual(rows(sim), { special: 'On ', midi: '--           ', swift: 'Off', reu: 'On ', georam: '-- ', krepl: 'On ',
    tdrive: 'Auto  ', debug: 'Off', mouse: 'On ', kbdout: 'Off', untested: 'Allow', dma: 'Off' });
  assert.equal(sim.press('u'), 'idle');
  assert.deepEqual([sim.mask, field(sim, 14, 29)], [4 | 16 | 32 | 512 | 1024, 'On '], 'u: USB Keyboard Out joins the set');
  assert.equal(sim.press('u'), 'idle');
  assert.deepEqual([sim.mask, field(sim, 14, 29)], [4 | 16 | 32 | 512, 'Off'], 'and leaves it');
  assert.match(sim.screen()[17], /^ {4}.d. {3}TDrive KERNAL DMA: Off$/);
  assert.equal(sim.press('d'), 'idle');
  assert.deepEqual([sim.mask, sim.cfg, field(sim, 17, 29)], [4 | 16 | 32 | 512, 0x8000 | 0x40, 'On '], 'd: TDrive KERNAL by DMA');
  assert.equal(sim.press('A'), 'idle');
  assert.ok(!sim.on);
  assert.deepEqual([sim.mask, field(sim, 8, 14), sim.color(8, 14)], [4 | 16 | 32 | 512, 'On ', DRKGREY]);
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
  assert.deepEqual([sim.mask, field(sim, 8, 34, 6)], [32, 'Agent '], 'one TDrive bit, the agent on the TR');
  for (const k of ['m', 'u']) assert.equal(sim.press(k), 'idle');
  assert.deepEqual([sim.mask, field(sim, 14, 29)], [1024, 'On '], 'USB Keyboard Out runs on the TR too');
  assert.equal(sim.press('d'), 'idle');
  assert.deepEqual([sim.cfg, field(sim, 17, 29)], [0, '-- '], 'no TDrive KERNAL DMA on the TR');
});

test('s turns the USB Light Pen on beside sets it fits on the TR+, and the TR shows it as --', { skip }, () => {
  const sim = page('tr-plus');
  assert.match(sim.screen()[18], /^ {4}.s. {7}USB Light Pen: Off$/);
  assert.equal(sim.press('a'), 'idle');
  assert.equal(field(sim, 18, 29), 'Off');
  assert.equal(sim.press('s'), 'idle');
  assert.deepEqual([sim.mask, field(sim, 18, 29)], [4096, 'On '], 'alone');
  assert.equal(field(sim, 5, 34), '-- ', 'the mouse reads the same USB devices');
  assert.equal(sim.press('s'), 'idle');
  assert.deepEqual([sim.mask, field(sim, 18, 29)], [0, 'Off']);
  const tr = page('tr');
  assert.equal(tr.press('a'), 'idle');
  assert.equal(tr.press('s'), 'idle');
  assert.deepEqual([tr.mask, field(tr, 18, 29)], [0, '-- ']);
});

test('t turns TeensyCPU on beside TDrive KERNAL alone on the TR+, and the TR shows it as --', { skip }, () => {
  const sim = page('tr-plus');
  assert.match(sim.screen()[19], /^ {4}.t. {11}TeensyCPU: --$/);
  assert.equal(sim.press('a'), 'idle');
  assert.equal(sim.press('m'), 'idle');
  assert.equal(field(sim, 19, 29), 'Off');
  assert.equal(sim.press('t'), 'idle');
  assert.deepEqual([sim.mask, field(sim, 19, 29)], [32 | 8192, 'On '], 'TDrive KERNAL and TeensyCPU');
  assert.deepEqual([field(sim, 7, 14), field(sim, 8, 14)], ['-- ', '-- '], 'nothing else fits beside it');
  assert.equal(sim.press('t'), 'idle');
  assert.deepEqual([sim.mask, field(sim, 19, 29)], [32, 'Off']);
  const tr = page('tr');
  assert.equal(tr.press('a'), 'idle');
  assert.equal(tr.press('m'), 'idle');
  assert.equal(tr.press('t'), 'idle');
  assert.deepEqual([tr.mask, field(tr, 19, 29)], [32, '-- ']);
});

// The User Interface/other settings have a page of their own, next after TeensyROM General.
test('the User Interface/other page holds the settings the General page had, and the USB mouse divider', { skip }, () => {
  const sim = new SettingsSim({ board: 'tr-plus' });
  assert.equal(sim.start(), 'idle');
  assert.equal(sim.press('3'), 'idle');
  const s = sim.screen();
  assert.match(s[2], /Config: User Interface\/other/);
  assert.match(s[5], /a.*USB Host Serial Dev:/);
  assert.match(s[11], /g\/G.*USB Mouse Divider:/);
  assert.equal(field(sim, 11, 29), '4  ', 'a stored 0 shows the default divider');
  assert.equal(sim.press('g'), 'idle');
  assert.equal(field(sim, 11, 29), '5  ');
  for (const k of ['G', 'G', 'G', 'G', 'G']) assert.equal(sim.press(k), 'idle');
  assert.equal(field(sim, 11, 29), '31 ', '1 wraps to the largest');
  assert.ok(!sim.screen().some((l) => /Untested IO combos/.test(l)), 'the Multi IO switch stays on the General page');
  assert.ok(!sim.log.some((l) => /scrolled|PLOT/.test(l)), sim.log.join('; '));
});
