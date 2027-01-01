// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';

import { byRoutine, parseProfile, parseSymbols } from './pc-profile.mjs';

const SYMBOLS = parseSymbols('al a7ae .bNEWSTT\nal a7e1 .bGONE\nal b08b .bPTRGET\nal ffd2 .kCHROUT\nal 0073 .CHRGET\n');

const LOG = `TeensyCPU profile: 900 ms
  6502 PCs: 1000 samples, one each 2048 cycles emulated
  pc $a7ae-$a7b1 100
  pc $a7b4-$a7b7 50
  pc $a7e0-$a7e3 30
  pc $b08c-$b08f 200
  pc $c000-$c003 10
  pc $0000-$00ff 40
  pc $0800-$08ff 20
  pc other 550
`;

test('parseSymbols keeps the ROMs\' symbols, in order, without the b/k prefix', () => {
  assert.deepEqual(SYMBOLS.map((s) => s.name), ['NEWSTT', 'GONE', 'PTRGET', 'CHROUT']);
});

test('the last profile in a log is read', () => {
  const p = parseProfile('  6502 PCs: 5 samples\n  pc $a7ae-$a7b1 5\n' + LOG);
  assert.equal(p.samples, 1000);
  assert.equal(p.rows.length, 7);
  assert.equal(p.other, 550);
});

test('PCs sum by the routine at or before them; RAM by page', () => {
  const groups = byRoutine(parseProfile(LOG), SYMBOLS);
  assert.deepEqual(groups.map((g) => [g.name, g.n]), [
    ['PTRGET $B08B', 200],
    ['NEWSTT $A7AE', 180],  // a range straddling GONE counts for the routine it starts in
    ['page $00 (CHRGET is there)', 40],
    ['RAM $0800', 20],
    ['$C000', 10],
  ]);
});
