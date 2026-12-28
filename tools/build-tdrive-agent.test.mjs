// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { commandExists } from './lib/toolchain.mjs';
import { agentHeader, agentLayout, AGENT_SOURCE, AGENT_HEADER } from './build-tdrive-agent.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const committed = fs.readFileSync(path.join(root, AGENT_HEADER), 'utf8').replaceAll('\r\n', '\n');
const layout = agentLayout(fs.readFileSync(path.join(root, AGENT_SOURCE), 'utf8'));
const committedBytes = Uint8Array.from([...committed.slice(committed.indexOf('{')).matchAll(/0x([0-9a-f]{2})/g)].map((m) => parseInt(m[1], 16)));

test('the source names Multi IO\'s agent layout', () => {
  assert.deepEqual(layout, { base: 0xde0a, mailbox: 0xdf40, window: 0xdf80 });
});

test('the committed header is what the generator writes for its own bytes', () => {
  assert.equal(agentHeader(committedBytes, layout), committed);
});

test('an agent that would run past IO1 is refused', () => {
  assert.throws(() => agentHeader(new Uint8Array(247), layout), /must lie in IO1/);
});

// The real check: ACME's bytes are the committed ones. Skipped without ACME locally; CI installs it, so there a missing
// assembler is a failure rather than a silent pass (as in build-c64.test.mjs).
const inCi = !['', '0', 'false'].includes(process.env.CI ?? '');
test('assembling tdagent.asm reproduces the committed td_agent.h', { skip: !commandExists('acme') && !inCi && 'acme is not on PATH' }, () => {
  assert.ok(commandExists('acme'), 'CI installs ACME, so this test must not skip there');
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'tdrive-agent-test-'));
  try {
    const out = path.join(dir, 'td_agent.h');
    const r = spawnSync(process.execPath, [path.join(root, 'tools/build-tdrive-agent.mjs'), '--out', out], { encoding: 'utf8' });
    assert.equal(r.status, 0, r.stdout + r.stderr);
    assert.equal(fs.readFileSync(out, 'utf8'), committed, 'td_agent.h differs from what tdagent.asm assembles to: run node tools/build-tdrive-agent.mjs');
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
