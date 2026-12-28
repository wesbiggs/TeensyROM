// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { commandExists } from './lib/toolchain.mjs';
import { headerRuns, kernalHeader, parseLabels, patchRuns, KERNAL_HEADER } from './build-tdrive-kernal.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const committed = fs.readFileSync(path.join(root, KERNAL_HEADER), 'utf8').replaceAll('\r\n', '\n');

test('the committed table is what the generator writes for its own runs', () => {
  assert.equal(kernalHeader(headerRuns(committed)), committed);
});

test('runs come from the P_XXXX / P_XXXX_end labels, in address order', () => {
  const labels = parseLabels(['al C:e005 .P_E005', 'al C:e007 .P_E005_end', 'al C:e000 .P_E000', 'al C:e002 .P_E000_end', 'al C:e001 .other'].join('\n'));
  const runs = patchRuns(Uint8Array.from([1, 2, 0, 0, 0, 3, 4]), labels);
  assert.deepEqual(runs.map((r) => [r.addr, [...r.data]]), [[0xe000, [1, 2]], [0xe005, [3, 4]]]);
  assert.throws(() => patchRuns(Uint8Array.from([1, 2, 0, 0, 0, 3, 4, 9]), labels), /code outside a P_XXXX block/);
  assert.throws(() => patchRuns(new Uint8Array(2), parseLabels('al C:e001 .P_E000\nal C:e003 .P_E000_end')), /not where its name says/);
  assert.throws(() => patchRuns(new Uint8Array(2), parseLabels('al C:e000 .P_E000')), /has no P_E000_end/);
});

// The real check: ACME's runs are the committed ones. Skipped without ACME locally; CI installs it, so there a missing
// assembler is a failure rather than a silent pass (as in build-c64.test.mjs).
const inCi = !['', '0', 'false'].includes(process.env.CI ?? '');
test('assembling tdkernal.asm reproduces the committed td_kpatch.h', { skip: !commandExists('acme') && !inCi && 'acme is not on PATH' }, () => {
  assert.ok(commandExists('acme'), 'CI installs ACME, so this test must not skip there');
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'tdrive-kernal-test-'));
  try {
    const out = path.join(dir, 'td_kpatch.h');
    const r = spawnSync(process.execPath, [path.join(root, 'tools/build-tdrive-kernal.mjs'), '--out', out], { encoding: 'utf8' });
    assert.equal(r.status, 0, r.stdout + r.stderr);
    assert.equal(fs.readFileSync(out, 'utf8'), committed, 'td_kpatch.h differs from what tdkernal.asm assembles to: run node tools/build-tdrive-kernal.mjs');
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
