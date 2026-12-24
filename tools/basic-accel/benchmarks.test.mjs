// SPDX-License-Identifier: MIT
// The Rugg/Feldman BASIC benchmarks (benchmarks/rugg-feldman-*.bas) on the model, where the C64's
// ROMs are installed: each runs to its end natively and on BasicEmu.h, leaves the same screen, and
// runs faster emulated. Each adds work to the one before, so natively each takes longer.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';

import { commandExists } from '../lib/toolchain.mjs';
import { findRoms, prepare, ALL_HOOKS } from './emu-model.mjs';

const roms = findRoms();
const skip = (!commandExists('cc') && 'cc is not on PATH') || (!roms && 'no C64 ROMs (install VICE with its ROMs, or set C64_BASIC_ROM, C64_KERNAL_ROM and C64_CHARGEN_ROM)');
const DIR = path.join(import.meta.dirname, 'benchmarks');

test('the Rugg/Feldman benchmarks run on the model as they do natively, and faster', { skip }, () => {
  let previous = 0;
  for (let n = 1; n <= 8; n++) {
    const run = prepare(roms, fs.readFileSync(path.join(DIR, `rugg-feldman-${n}.bas`), 'utf8'));
    const native = run({ native: true });
    const emulated = run({ speed: 20, hooks: ALL_HOOKS });
    assert.equal(emulated.screen, native.screen, `BM${n}: the same screen`);
    assert.ok(native.jiffies > previous, `BM${n}: ${native.jiffies} jiffies natively, BM${n - 1} took ${previous}`);
    assert.ok(emulated.jiffies < native.jiffies / 4, `BM${n}: ${emulated.jiffies} jiffies emulated, ${native.jiffies} natively`);
    previous = native.jiffies;
  }
});

test('the chained Rugg/Feldman listing runs all eight on the model, and faster', { skip }, () => {
  const run = prepare(roms, fs.readFileSync(path.join(DIR, 'rugg-feldman-all.bas'), 'utf8'));
  const native = run({ native: true });
  const emulated = run({ speed: 20, hooks: ALL_HOOKS });
  assert.ok(native.jiffies > 15000, `${native.jiffies} jiffies natively, the eight alone take about 15,700`);
  assert.ok(emulated.jiffies < native.jiffies / 4, `${emulated.jiffies} jiffies emulated, ${native.jiffies} natively`);
});
