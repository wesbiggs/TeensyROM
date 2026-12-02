// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'teensytls_name_harness.cpp');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'teensytls-name-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE],
    { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(command) {
  const ran = spawnSync(harness(), { input: command + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  const out = ran.stdout.trim();
  return out === '-' ? null : out.slice(1, -1);
}

test('a URL is named for the last segment of its path, query and fragment removed', { skip }, () => {
  // csdb.dk's download.php?id= redirects here; this is the name it must save as.
  assert.equal(run('url //storage/OtagqfOSnWlxTdMS.php/285739/OutRun-PETSCII.zip'), 'OutRun-PETSCII.zip');
  assert.equal(run('url /release/download.php?id=328137'), 'download.php');
  assert.equal(run('url /files/demo.prg#top'), 'demo.prg');
  assert.equal(run('url /files/'), '');
  assert.equal(run('url /'), '');
});

test('Content-Disposition gives its filename, quoted or not', { skip }, () => {
  // csdb.dk's final response, as sent
  assert.equal(run('disposition  attachment; filename="OutRun-PETSCII.zip";'), 'OutRun-PETSCII.zip');
  // GitHub's release asset host
  assert.equal(run('disposition  attachment; filename=gh_2.40.0_checksums.txt'), 'gh_2.40.0_checksums.txt');
  assert.equal(run('disposition attachment;FILENAME = "a b.d64"'), 'a b.d64');
  assert.equal(run('disposition attachment; filename*=UTF-8\'\'x.zip'), null);
  assert.equal(run('disposition attachment; filename*=UTF-8\'\'x.zip; filename="y.zip"'), 'y.zip');
  assert.equal(run('disposition inline'), null);
  assert.equal(run('disposition attachment; filename="unterminated'), null);
});

test('a name from the network that is a path or no FAT name is refused', { skip }, () => {
  assert.equal(run('savable OutRun-PETSCII.zip'), '1');
  assert.equal(run('savable a b.d64'), '1');
  for (const name of ['../ca.pem', 'dir/x.prg', 'a\\b', 'c:x', 'what?', 'a*b', '..', '.', '']) {
    assert.equal(run(`savable ${name}`), '0', name);
  }
  // SdFat drops leading spaces and trailing dots and spaces, so these open
  // WebGet.txt and would get past NameReserved's compare with the list's name.
  for (const name of [' WebGet.txt', 'WebGet.txt.', 'WebGet.txt ', 'WebGet.txt. .']) {
    assert.equal(run(`savable ${name}`), '0', JSON.stringify(name));
  }
  assert.equal(run(`savable ${'x'.repeat(255)}`), '1');
  assert.equal(run(`savable ${'x'.repeat(256)}`), '0');
});
