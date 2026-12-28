// SPDX-License-Identifier: MIT
// A host harness spoken to one request at a time over two named pipes, so a test that runs the 6502 (or plays it) can call into C
// code synchronously: a request is one line, its reply one line. The harness takes the two pipe paths as its first arguments, opens
// the requests pipe for reading and then the replies pipe for writing, and ends at "quit" or when the requests pipe closes. Used by
// tools/c64/tdrive-bus.mjs and Source/Teensy/tests/tdrive-vec.test.js. Named pipes: not on Windows.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn, spawnSync } from 'node:child_process';

const builtExes = new Map();

// source built once per process with the host's C compiler (C++ for a .cpp); returns the executable
export function buildC(source, flags) {
  const cpp = source.endsWith('.cpp');
  flags ??= [cpp ? '-std=gnu++17' : '-std=c99', '-O2', '-Wall', '-Wextra', '-Werror'];
  if (builtExes.has(source)) return builtExes.get(source);
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'pipe-server-'));
  const exe = path.join(dir, path.basename(source).replace(/\.\w+$/, ''));
  const r = spawnSync(cpp ? 'c++' : 'cc', [...flags, '-o', exe, source], { encoding: 'utf8' });
  if (r.status !== 0) throw new Error(r.stderr);
  process.once('exit', () => fs.rmSync(dir, { recursive: true, force: true }));
  builtExes.set(source, exe);
  return exe;
}

export class PipeServer {
  constructor(exe, args = []) {
    this.dir = fs.mkdtempSync(path.join(os.tmpdir(), 'pipe-server-'));
    const req = path.join(this.dir, 'req');
    const rsp = path.join(this.dir, 'rsp');
    for (const f of [req, rsp]) {
      const r = spawnSync('mkfifo', [f]);
      if (r.status !== 0) throw new Error(`mkfifo ${f} failed`);
    }
    this.child = spawn(exe, [req, rsp, ...args], { stdio: ['ignore', 'ignore', 'inherit'] });
    this.out = fs.openSync(req, 'w');          // both sides open in the same order, so neither waits for good
    this.in = fs.openSync(rsp, 'r');
    this.pending = '';
    this.buf = Buffer.alloc(1 << 16);
  }

  call(line) {
    fs.writeSync(this.out, line + '\n');
    for (;;) {
      const nl = this.pending.indexOf('\n');
      if (nl >= 0) {
        const reply = this.pending.slice(0, nl);
        this.pending = this.pending.slice(nl + 1);
        if (reply === 'error') throw new Error(`${path.basename(this.child.spawnfile)}: ${line.slice(0, 80)} failed`);
        return reply;
      }
      const n = fs.readSync(this.in, this.buf, 0, this.buf.length, null);
      if (n === 0) throw new Error(`${path.basename(this.child.spawnfile)} ended`);
      this.pending += this.buf.toString('latin1', 0, n);
    }
  }

  shutdown() {
    try { fs.writeSync(this.out, 'quit\n'); } catch { /* already gone */ }
    fs.closeSync(this.out);
    fs.closeSync(this.in);
    fs.rmSync(this.dir, { recursive: true, force: true });
  }
}
