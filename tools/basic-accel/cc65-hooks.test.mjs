// SPDX-License-Identifier: MIT
// Cc65Rt.h's ports of cc65's runtime routines for longs leave the 6502, RAM and the dirty bits as
// the routines themselves do, cycle for cycle, and a routine written over or banked out is run as
// it now is (cc65_equiv.c). Needs only a C compiler.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../lib/toolchain.mjs';

const skip = !commandExists('cc') && 'cc is not on PATH';

test("cc65's long routines answered in C match the routines, cycle for cycle", { skip }, () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'cc65-equiv-'));
  const exe = path.join(dir, 'cc65_equiv');
  const built = spawnSync('cc', ['-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-o', exe, path.join(import.meta.dirname, 'cc65_equiv.c')],
    { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const ran = spawnSync(exe, ['3000'], { encoding: 'utf8' });
  const lines = ran.stdout.trim().split('\n');
  assert.deepEqual(lines.filter((l) => !l.startsWith('ok ')), []);
  assert.equal(lines.length, 13);
  assert.equal(ran.status, 0, ran.stderr);
});
