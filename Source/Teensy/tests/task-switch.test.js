// SPDX-License-Identifier: MIT
// Task Switching's freeze, stub, restore and shadow (IO_Handlers/TaskSwitchCore.h), run on a 6510 model with every bus cycle by
// task_switch_harness.cpp. Each of its checks is one test here.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'task_switch_harness.cpp');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

function results() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'task-switch-'));
  const out = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', out, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const ran = spawnSync(out, { encoding: 'utf8' });
  return { status: ran.status, lines: ran.stdout.split(/\r?\n/).filter(Boolean), stderr: ran.stderr };
}

const ran = skip ? null : results();

test('the harness runs every check', { skip }, () => {
  assert.ok(ran.lines.length >= 19, ran.stdout);
  assert.equal(ran.status, ran.lines.filter((l) => l.startsWith('fail')).length, ran.stderr);
});

for (const line of ran ? ran.lines : []) {
  // check names hold no colon, so a failure's reason starts at its first one
  const name = line.startsWith('ok ') ? line.slice(3) : line.replace(/^fail /, '').replace(/: .*$/, '');
  test(name, () => assert.ok(line.startsWith('ok '), line));
}
