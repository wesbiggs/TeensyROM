// SPDX-License-Identifier: MIT
// EmuMicro.h on the host: each case's program runs to its end, through the number of
// instructions it was built for.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../lib/toolchain.mjs';

test('every EmuMicro case runs its body 16 x 65536 times, in its loop', { skip: !commandExists('cc') && 'cc is not on PATH' }, () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'emu-micro-'));
  try {
    const exe = path.join(dir, 'emu_micro');
    const built = spawnSync('cc', ['-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-o', exe, path.join(import.meta.dirname, 'emu_micro.c')],
      { encoding: 'utf8' });
    assert.equal(built.status, 0, built.stderr);
    const ran = spawnSync(exe, [], { encoding: 'utf8' });
    assert.equal(ran.status, 0, ran.stdout + ran.stderr);
    const out = JSON.parse(ran.stdout);
    assert.equal(out.ok, true);
    const loop = 3 + 2 * out.rounds + 2 * (out.rounds / 256);  // LDX, LDY, SEI; DEY, BNE; DEX, BNE
    for (const [i, c] of out.cases.entries())
      assert.equal(c.instructions, loop + (i ? out.body * out.rounds : 0), c.name);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
