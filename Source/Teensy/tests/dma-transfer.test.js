// SPDX-License-Identifier: MIT
// A CIA's interrupt control register mostly misses a single DMA write on an NTSC C128, so a transfer
// repeats that byte in consecutive cycles.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const SOURCE = path.join(import.meta.dirname, '../MinimalBoot/Common/DMAControl.c');
const HARNESS_SOURCE = path.join(import.meta.dirname, 'dma_transfer_harness.c');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('cc') && !inCi && 'cc is not on PATH';

function body(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  return source.slice(start, source.indexOf('\n}\n', start) + 3);
}

let harness;
function transfer(route, kind, fixed, address, bytes, taken = 0) {
  if (!harness) {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'dma-transfer-'));
    const source = fs.readFileSync(SOURCE, 'utf8').replaceAll('\r\n', '\n');
    const code = path.join(dir, 'dma.c');
    fs.writeFileSync(code, source.match(/^#define DMA_ICR_WRITES.*\n/m)[0] + 'static ' + body(source, 'inline bool DMAWritesByteAgain(') +
      body(source, 'void DMATransferISR()') + body(source, 'FASTRUN void DMADrivenTransfer()'));
    const exe = path.join(dir, 'harness.exe');
    const built = spawnSync('cc', ['-std=gnu11', `-DDMA_CODE="${code.replaceAll('\\', '/')}"`, HARNESS_SOURCE, '-o', exe], { encoding: 'utf8' });
    assert.equal(built.status, 0, built.stderr);
    harness = exe;
  }
  const ran = spawnSync(harness, [route, kind, fixed, address, bytes, taken].map(String), { encoding: 'utf8', timeout: 10000 });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.trim().split(/\r?\n/);
}

const times = (count, line) => Array(count).fill(line);

// DMADrivenTransfer makes the transfers of a keyboard grab, and every other command's during one
for (const route of ['isr', 'driven']) {
  test(`${route}: a byte for a CIA interrupt control register goes out eight times, its neighbours once`, { skip }, () => {
    for (const page of ['dc', 'dd']) {
      assert.deepEqual(transfer(route, 'w', 0, `${page}0c`, 3), [`${page}0c 80`, ...times(8, `${page}0d 81`), `${page}0e 82`]);
      assert.deepEqual(transfer(route, 'w', 0, `${page}fd`, 1), times(8, `${page}fd 80`));
    }
    assert.deepEqual(transfer(route, 'w', 1, 'dd0d', 2), [...times(8, 'dd0d 80'), ...times(8, 'dd0d 81')]);
  });

  test(`${route}: the eight are consecutive, so a cycle the VIC takes starts them again`, { skip }, () => {
    assert.deepEqual(transfer(route, 'w', 0, 'dd0d', 1, 4), [...times(3, 'dd0d 80'), 'skip', ...times(8, 'dd0d 80')]);
  });

  test(`${route}: reads, and writes anywhere else, go out once`, { skip }, () => {
    assert.deepEqual(transfer(route, 'r', 0, 'dd0d', 1), ['dd0d 80']);
    for (const address of ['dd0e', 'd40d', 'de0d', '5c0d']) assert.deepEqual(transfer(route, 'w', 0, address, 1), [`${address} 80`]);
    assert.deepEqual(transfer(route, 'w', 1, 'dd0c', 2), ['dd0c 80', 'dd0c 81']);
  });
}
