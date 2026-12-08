// SPDX-License-Identifier: MIT
// Cpu6502.h against tools/lib/mos6502.mjs, one instruction at a time from the same state, and
// its cycle counts against the NMOS table.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';
import { Mos6502, OPCODES, FLAG } from '../../../tools/lib/mos6502.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'cpu6502_harness.c');
const CASES_PER_OPCODE = 300;

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('cc') && !inCi && 'cc is not on PATH';

// Cycles per documented opcode on the NMOS part, before the page-cross and branch extras
const BASE_CYCLES = `
7 6 - - - 3 5 - 3 2 2 - - 4 6 -
2 5 - - - 4 6 - 2 4 - - - 4 7 -
6 6 - - 3 3 5 - 4 2 2 - 4 4 6 -
2 5 - - - 4 6 - 2 4 - - - 4 7 -
6 6 - - - 3 5 - 3 2 2 - 3 4 6 -
2 5 - - - 4 6 - 2 4 - - - 4 7 -
6 6 - - - 3 5 - 4 2 2 - 5 4 6 -
2 5 - - - 4 6 - 2 4 - - - 4 7 -
- 6 - - 3 3 3 - 2 - 2 - 4 4 4 -
2 6 - - 4 4 4 - 2 5 2 - - 5 - -
2 6 2 - 3 3 3 - 2 2 2 - 4 4 4 -
2 5 - - 4 4 4 - 2 4 2 - 4 4 4 -
2 6 - - 3 3 5 - 2 2 2 - 4 4 6 -
2 5 - - - 4 6 - 2 4 - - - 4 7 -
2 6 - - 3 3 5 - 2 2 2 - 4 4 6 -
2 5 - - - 4 6 - 2 4 - - - 4 7 -
`.trim().split(/\s+/).map((c) => (c === '-' ? null : Number(c)));

const JAMS = [0x02, 0x12, 0x22, 0x32, 0x42, 0x52, 0x62, 0x72, 0x92, 0xb2, 0xd2, 0xf2];
const READS = new Set(['ADC', 'AND', 'CMP', 'EOR', 'LDA', 'LDX', 'LDY', 'ORA', 'SBC']);
const MODIFIES = new Set(['ASL', 'LSR', 'ROL', 'ROR', 'INC', 'DEC']);
// a branch with offset 0 is taken and still lands on the next instruction, so take comes from P
const BRANCHES = {
  BCC: (p) => !(p & FLAG.C), BCS: (p) => p & FLAG.C, BNE: (p) => !(p & FLAG.Z), BEQ: (p) => p & FLAG.Z,
  BPL: (p) => !(p & FLAG.N), BMI: (p) => p & FLAG.N, BVC: (p) => !(p & FLAG.V), BVS: (p) => p & FLAG.V,
};
const OPERAND_BYTES = { imp: 0, acc: 0, imm: 1, rel: 1, zp: 1, zpx: 1, zpy: 1, indx: 1, indy: 1, abs: 2, absx: 2, absy: 2, ind: 2 };

// the same as Cpu6502TestByte in the harness
function testByte(seed, address) {
  let h = (Math.imul(address, 0x9e3779b1) ^ seed) >>> 0;
  h = (h ^ (h >>> 15)) >>> 0;
  h = Math.imul(h, 0x85ebca77) >>> 0;
  h = (h ^ (h >>> 13)) >>> 0;
  return h & 0xff;
}

function random(seed) {
  let s = seed >>> 0 || 1;
  return () => {
    s ^= s << 13; s >>>= 0;
    s ^= s >>> 17;
    s ^= s << 5; s >>>= 0;
    return s;
  };
}

const hex = (v, digits = 2) => v.toString(16).padStart(digits, '0');

// A case is a start state plus the bytes it sets; any other byte is testByte(seed, address).
function makeCases() {
  const next = random(0x6502);
  const cases = [];
  // operand bytes that land near page and zero-page ends, so crossings and wraps are common
  const edgy = () => [0x00, 0x01, 0x7f, 0x80, 0xfe, 0xff][next() % 6];
  for (const [opcode, { mode }] of OPCODES) {
    for (let i = 0; i < CASES_PER_OPCODE; i++) {
      const pc = i % 50 === 0 ? 0xfffe - (i % 3) : next() & 0xffff;
      const c = {
        seed: next(), pc, a: next() & 0xff, x: next() & 0xff, y: next() & 0xff, s: next() & 0xff,
        p: (next() & 0xff & ~FLAG.B) | FLAG.U, irq: 0, nmi: 0, bytes: new Map([[pc, opcode]]),
      };
      for (let b = 1; b <= OPERAND_BYTES[mode]; b++) c.bytes.set((pc + b) & 0xffff, next() % 2 ? edgy() : next() & 0xff);
      if (mode === 'indy' || mode === 'indx') {
        // the pointer itself, near a page end, so the indexing crosses
        const z = mode === 'indy' ? c.bytes.get((pc + 1) & 0xffff) : (c.bytes.get((pc + 1) & 0xffff) + c.x) & 0xff;
        if (!c.bytes.has(z)) c.bytes.set(z, next() % 2 ? edgy() : next() & 0xff);
      }
      cases.push(c);
    }
  }
  // an interrupt taken before the instruction: the instruction is then the one at the vector
  for (let i = 0; i < 600; i++) {
    const nmi = i % 2;
    const vector = nmi ? 0xfffa : 0xfffe;
    const to = 0x2000 + (next() & 0x7fff);
    const opcodes = [...OPCODES.keys()];
    const op = opcodes[next() % opcodes.length];
    const pc = next() & 0xffff;
    // an IRQ with I set is not taken, and the instruction at PC runs instead
    const c = {
      seed: next(), pc, a: next() & 0xff, x: next() & 0xff, y: next() & 0xff, s: next() & 0xff,
      p: (next() & 0xff & ~FLAG.B) | FLAG.U, irq: nmi ? next() & 1 : 1, nmi,
      bytes: new Map([[pc, op], [vector, to & 0xff], [vector + 1, to >> 8], [to, op]]),
    };
    cases.push(c);
  }
  return cases;
}

const line = (c) =>
  [c.seed, c.pc, c.a, c.x, c.y, c.s, c.p, c.irq, c.nmi].map((v) => v.toString(16)).join(' ') +
  [...c.bytes].map(([at, v]) => ` ${hex(at, 4)}:${hex(v)}`).join('');

// mos6502.mjs on the same state; it has no cycle counts, so they come from the table
function reference(c) {
  const mem = new Map(c.bytes);
  const writes = [];
  const read = (at) => (mem.has(at) ? mem.get(at) : testByte(c.seed, at));
  const cpu = new Mos6502({ read, write: (at, v) => { mem.set(at, v); writes.push([at, v]); } });
  Object.assign(cpu, { pc: c.pc, a: c.a, x: c.x, y: c.y, s: c.s, p: c.p });
  let cycles = 0;
  if (c.nmi) { cpu.nmi(); cycles += 7; } else if (c.irq && !(c.p & FLAG.I)) { cpu.irq(); cycles += 7; }
  const at = cpu.pc;
  const opcode = read(at);
  const { mnemonic, mode } = OPCODES.get(opcode);
  const operand = read((at + 1) & 0xffff);
  const operand16 = operand | (read((at + 2) & 0xffff) << 8);
  const before = { x: cpu.x, y: cpu.y, p: cpu.p };
  const modified = MODIFIES.has(mnemonic) && mode !== 'acc' ? read(address(mode)) : null;
  cpu.step();
  cycles += BASE_CYCLES[opcode];
  if (READS.has(mnemonic)) {
    let base = null;
    let index = 0;
    if (mode === 'absx') [base, index] = [operand16, before.x];
    if (mode === 'absy') [base, index] = [operand16, before.y];
    if (mode === 'indy') [base, index] = [read(operand) | (read((operand + 1) & 0xff) << 8), before.y];
    if (base !== null && ((base + index) & 0xff00) !== (base & 0xff00)) cycles++;
  }
  if (BRANCHES[mnemonic]?.(before.p)) {
    const fallThrough = (at + 2) & 0xffff;
    cycles += (cpu.pc & 0xff00) === (fallThrough & 0xff00) ? 1 : 2;
  }
  return { cpu, cycles, writes, modified };

  function address(m) {
    if (m === 'zp') return operand;
    if (m === 'zpx') return (operand + cpu.x) & 0xff;
    if (m === 'abs') return operand16;
    return (operand16 + cpu.x) & 0xffff;
  }
}

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'cpu6502-'));
  harnessPath = path.join(dir, 'cpu6502_harness');
  const built = spawnSync('cc', ['-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(cases) {
  const ran = spawnSync(harness(), [], { input: cases.map(line).join('\n') + '\n', encoding: 'utf8', maxBuffer: 1 << 28 });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.trim().split('\n').map((out) => {
    const [stop, pc, a, x, y, s, p, cycles, ...writes] = out.split(' ');
    return {
      stop, pc: parseInt(pc, 16), a: parseInt(a, 16), x: parseInt(x, 16), y: parseInt(y, 16), s: parseInt(s, 16),
      p: parseInt(p, 16), cycles: Number(cycles), writes: writes.map((w) => w.split(':').map((v) => parseInt(v, 16))),
    };
  });
}

test('each documented opcode matches mos6502.mjs, its writes included', { skip }, () => {
  const cases = makeCases();
  const results = run(cases);
  assert.equal(results.length, cases.length);
  let failures = 0;
  cases.forEach((c, i) => {
    const want = reference(c);
    const got = results[i];
    const { cpu } = want;
    // a read-modify-write on memory writes its operand back unchanged before the result
    const last = want.writes.at(-1);
    const wantWrites = want.modified === null ? want.writes : [...want.writes.slice(0, -1), [last[0], want.modified], last];
    const same = got.stop === 'ran' && got.pc === cpu.pc && got.a === cpu.a && got.x === cpu.x && got.y === cpu.y &&
      got.s === cpu.s && got.p === cpu.p && got.cycles === want.cycles &&
      JSON.stringify(got.writes) === JSON.stringify(wantWrites);
    if (!same && failures++ < 10) {
      console.error(`case ${line(c)}\n  got  ${JSON.stringify(got)}\n  want ${JSON.stringify({ pc: cpu.pc, a: cpu.a, x: cpu.x, y: cpu.y, s: cpu.s, p: cpu.p, cycles: want.cycles, writes: wantWrites })}`);
    }
  });
  assert.equal(failures, 0, `${failures} of ${cases.length} cases differ`);
});

test('JAM opcodes stop on themselves, and ANE and LXA, whose result differs between chips, as undefined', { skip }, () => {
  const cases = [];
  for (let op = 0; op < 256; op++) {
    if (OPCODES.has(op) || UNDOCUMENTED.has(op)) continue;
    cases.push({ seed: op, pc: 0x1234, a: 1, x: 2, y: 3, s: 0xf0, p: FLAG.U, irq: 0, nmi: 0, bytes: new Map([[0x1234, op]]) });
  }
  const results = run(cases);
  cases.forEach((c, i) => {
    const op = c.bytes.get(0x1234);
    const got = results[i];
    assert.equal(got.stop, JAMS.includes(op) ? 'jam' : UNSTABLE.includes(op) ? 'undefined' : 'ran', `opcode ${hex(op)}`);
    assert.deepEqual([got.pc, got.a, got.x, got.y, got.s, got.cycles, got.writes.length], [0x1234, 1, 2, 3, 0xf0, 0, 0], `opcode ${hex(op)}`);
  });
});

// The undocumented opcodes Cpu6502.h runs: [mnemonic, mode, NMOS cycles before a read's page-cross extra]
const UNDOCUMENTED = new Map();
const UNSTABLE = [0x8b, 0xab];
const COMBO_MODES = [['zp', 0x00, 5], ['zpx', 0x10, 6], ['abs', 0x08, 6], ['absx', 0x18, 7], ['absy', 0x14, 7], ['indx', -0x04, 8], ['indy', 0x0c, 8]];
for (const [mnemonic, base] of [['SLO', 0x07], ['RLA', 0x27], ['SRE', 0x47], ['RRA', 0x67], ['DCP', 0xc7], ['ISC', 0xe7]])
  for (const [mode, offset, cycles] of COMBO_MODES) UNDOCUMENTED.set(base + offset, [mnemonic, mode, cycles]);
for (const [op, mnemonic, mode, cycles] of [
  [0x87, 'SAX', 'zp', 3], [0x97, 'SAX', 'zpy', 4], [0x8f, 'SAX', 'abs', 4], [0x83, 'SAX', 'indx', 6],
  [0xa7, 'LAX', 'zp', 3], [0xb7, 'LAX', 'zpy', 4], [0xaf, 'LAX', 'abs', 4], [0xbf, 'LAX', 'absy', 4], [0xa3, 'LAX', 'indx', 6], [0xb3, 'LAX', 'indy', 5],
  [0xbb, 'LAS', 'absy', 4], [0x0b, 'ANC', 'imm', 2], [0x2b, 'ANC', 'imm', 2], [0x4b, 'ALR', 'imm', 2], [0x6b, 'ARR', 'imm', 2],
  [0xcb, 'SBX', 'imm', 2], [0xeb, 'USBC', 'imm', 2],
  [0x93, 'SHA', 'indy', 6], [0x9f, 'SHA', 'absy', 5], [0x9e, 'SHX', 'absy', 5], [0x9c, 'SHY', 'absx', 5], [0x9b, 'TAS', 'absy', 5],
  ...[0x1a, 0x3a, 0x5a, 0x7a, 0xda, 0xfa].map((op) => [op, 'NOP', 'imp', 2]),
  ...[0x80, 0x82, 0x89, 0xc2, 0xe2].map((op) => [op, 'NOP', 'imm', 2]),
  ...[0x04, 0x44, 0x64].map((op) => [op, 'NOP', 'zp', 3]),
  ...[0x14, 0x34, 0x54, 0x74, 0xd4, 0xf4].map((op) => [op, 'NOP', 'zpx', 4]),
  [0x0c, 'NOP', 'abs', 4],
  ...[0x1c, 0x3c, 0x5c, 0x7c, 0xdc, 0xfc].map((op) => [op, 'NOP', 'absx', 4]),
]) UNDOCUMENTED.set(op, [mnemonic, mode, cycles]);
const PAGE_CROSS_READS = new Set(['LAX', 'LAS', 'NOP']);

// One documented instruction on mos6502.mjs from A and P, with V as its immediate operand
function documented(opcode, a, p, v) {
  const mem = [opcode, v];
  const cpu = new Mos6502({ read: (at) => mem[at] ?? 0, write: () => {} });
  Object.assign(cpu, { pc: 0, a, x: 0, y: 0, s: 0xff, p });
  cpu.step();
  return { a: cpu.a, p: cpu.p };
}

// VICE's arr() (6510core.c)
function arr(a, p, v) {
  const t = a & v;
  let r = (t >> 1) | ((p & FLAG.C) << 7);
  const set = (f, on) => { p = on ? p | f : p & ~f; };
  if (!(p & FLAG.D)) {
    set(FLAG.N, r & 0x80); set(FLAG.Z, r === 0); set(FLAG.C, r & 0x40); set(FLAG.V, (r ^ (r << 1)) & 0x40);
    return { a: r, p };
  }
  set(FLAG.N, p & FLAG.C); set(FLAG.Z, r === 0); set(FLAG.V, (r ^ t) & 0x40);
  if ((t & 0x0f) + (t & 0x01) > 5) r = (r & 0xf0) | ((r + 6) & 0x0f);
  const carry = (t & 0xf0) + (t & 0x10) > 0x50;
  set(FLAG.C, carry);
  if (carry) r = (r & 0x0f) | ((r + 0x60) & 0xf0);
  return { a: r & 0xff, p };
}

function undocumentedReference(c) {
  const read = (at) => (c.bytes.has(at) ? c.bytes.get(at) : testByte(c.seed, at));
  const [mnemonic, mode, baseCycles] = UNDOCUMENTED.get(c.bytes.get(c.pc));
  const operand = read((c.pc + 1) & 0xffff);
  const operand16 = operand | (read((c.pc + 2) & 0xffff) << 8);
  let { a, x, s, p } = c;
  let base = null;
  let ea = null;
  if (mode === 'zp') ea = operand;
  if (mode === 'zpx') ea = (operand + x) & 0xff;
  if (mode === 'zpy') ea = (operand + c.y) & 0xff;
  if (mode === 'abs') ea = operand16;
  if (mode === 'absx') [base, ea] = [operand16, (operand16 + x) & 0xffff];
  if (mode === 'absy') [base, ea] = [operand16, (operand16 + c.y) & 0xffff];
  if (mode === 'indx') { const z = (operand + x) & 0xff; ea = read(z) | (read((z + 1) & 0xff) << 8); }
  if (mode === 'indy') { base = read(operand) | (read((operand + 1) & 0xff) << 8); ea = (base + c.y) & 0xffff; }
  const crossed = base !== null && (base & 0xff00) !== (ea & 0xff00);
  const length = { imp: 1, imm: 2, zp: 2, zpx: 2, zpy: 2, indx: 2, indy: 2, abs: 3, absx: 3, absy: 3 }[mode];
  let cycles = baseCycles + (PAGE_CROSS_READS.has(mnemonic) && crossed ? 1 : 0);
  const writes = [];
  const nz = (v) => { p = (p & ~(FLAG.N | FLAG.Z)) | (v & 0x80) | (v ? 0 : FLAG.Z); return v; };
  const v = mode === 'imm' ? operand : ea === null ? 0 : read(ea);
  const combo = (shiftOp, aluOp) => {
    const shifted = documented(shiftOp, v, p, 0);
    ({ a, p } = documented(aluOp, a, shifted.p, shifted.a));
    writes.push([ea, v], [ea, shifted.a]);
  };
  const sh = (value) => {
    const w = value & (((base >> 8) + 1) & 0xff);
    writes.push([crossed ? (w << 8) | (ea & 0xff) : ea, w]);
  };
  switch (mnemonic) {
    case 'SLO': combo(0x0a, 0x09); break;
    case 'RLA': combo(0x2a, 0x29); break;
    case 'SRE': combo(0x4a, 0x49); break;
    case 'RRA': combo(0x6a, 0x69); break;
    case 'DCP': writes.push([ea, v], [ea, (v - 1) & 0xff]); ({ p } = documented(0xc9, a, p, (v - 1) & 0xff)); break;
    case 'ISC': writes.push([ea, v], [ea, (v + 1) & 0xff]); ({ a, p } = documented(0xe9, a, p, (v + 1) & 0xff)); break;
    case 'SAX': writes.push([ea, a & x]); break;
    case 'LAX': a = x = nz(v); break;
    case 'LAS': a = x = s = nz(v & s); break;
    case 'ANC': a = nz(a & v); p = (p & ~FLAG.C) | (a >> 7); break;
    case 'ALR': ({ a, p } = documented(0x4a, a & v, p, 0)); break;
    case 'ARR': ({ a, p } = arr(a, p, v)); break;
    case 'SBX': p = (p & ~FLAG.C) | ((a & x) >= v ? FLAG.C : 0); x = nz(((a & x) - v) & 0xff); break;
    case 'USBC': ({ a, p } = documented(0xe9, a, p, v)); break;
    case 'SHA': sh(a & x); break;
    case 'SHX': sh(x); break;
    case 'SHY': sh(c.y); break;
    case 'TAS': s = a & x; sh(s); break;
    case 'NOP': break;
    default: throw new Error(mnemonic);
  }
  return { pc: (c.pc + length) & 0xffff, a, x, y: c.y, s, p, cycles, writes };
}

test('each undocumented opcode with a known NMOS behavior runs it, as VICE models it', { skip }, () => {
  const next = random(0x6510);
  const edgy = () => [0x00, 0x01, 0x7f, 0x80, 0xfe, 0xff][next() % 6];
  const cases = [];
  for (const [opcode, [, mode]] of UNDOCUMENTED) {
    for (let i = 0; i < CASES_PER_OPCODE; i++) {
      const pc = next() & 0xffff;
      const c = {
        seed: next(), pc, a: next() & 0xff, x: next() & 0xff, y: next() & 0xff, s: next() & 0xff,
        p: (next() & 0xff & ~FLAG.B & ~FLAG.I) | FLAG.U, irq: 0, nmi: 0, bytes: new Map([[pc, opcode]]),
      };
      const n = { imp: 0, imm: 1, zp: 1, zpx: 1, zpy: 1, indx: 1, indy: 1, abs: 2, absx: 2, absy: 2 }[mode];
      for (let b = 1; b <= n; b++) {
        const at = (pc + b) & 0xffff;
        if (!c.bytes.has(at)) c.bytes.set(at, next() % 2 ? edgy() : next() & 0xff);
      }
      cases.push(c);
    }
  }
  const results = run(cases);
  let failures = 0;
  cases.forEach((c, i) => {
    const want = undocumentedReference(c);
    const got = results[i];
    const same = got.stop === 'ran' && ['pc', 'a', 'x', 'y', 's', 'p', 'cycles'].every((k) => got[k] === want[k]) &&
      JSON.stringify(got.writes) === JSON.stringify(want.writes);
    if (!same && failures++ < 10) console.error(`case ${line(c)}\n  got  ${JSON.stringify(got)}\n  want ${JSON.stringify(want)}`);
  });
  assert.equal(failures, 0, `${failures} of ${cases.length} cases differ`);
});

// Worked examples from the NMOS descriptions, apart from the code both sides above share
test('ARR, SBX and SHA on hand-worked values', { skip }, () => {
  const at = 0x1000;
  const one = (bytes, regs) => ({ seed: 1, pc: at, a: 0, x: 0, y: 0, s: 0xff, p: FLAG.U, irq: 0, nmi: 0, ...regs, bytes: new Map(bytes) });
  const [arrBinary, arrDecimal, sbx, shaCross] = run([
    // $FF AND $FF, ROR with C set: $FF; C from bit 6, V from bit 6 XOR bit 5
    one([[at, 0x6b], [at + 1, 0xff]], { a: 0xff, p: FLAG.U | FLAG.C }),
    // decimal: $99 AND $FF = $99, ROR = $4C; low digit 9 + 1 > 5: $42; high $90 + $10 > $50: $A2, C set
    one([[at, 0x6b], [at + 1, 0xff]], { a: 0x99, p: FLAG.U | FLAG.D }),
    // ($F0 AND $3C) - $31 = $30 - $31 = $FF, borrow (C clear), D ignored
    one([[at, 0xcb], [at + 1, 0x31]], { a: 0xf0, x: 0x3c, p: FLAG.U | FLAG.D }),
    // SHA ($20),Y with ($20) = $12FF, Y = 1: $1300 crosses a page; $0F AND $0F AND ($12 + 1) = $03, which also
    // replaces the address's high byte: $03 at $0300
    one([[at, 0x93], [at + 1, 0x20], [0x20, 0xff], [0x21, 0x12]], { a: 0x0f, x: 0x0f, y: 1 }),
  ]);
  assert.deepEqual([arrBinary.a, arrBinary.p & (FLAG.C | FLAG.V | FLAG.N | FLAG.Z)], [0xff, FLAG.C | FLAG.N]);
  assert.deepEqual([arrDecimal.a, arrDecimal.p & (FLAG.C | FLAG.Z)], [0xa2, FLAG.C]);
  assert.deepEqual([sbx.x, sbx.a, sbx.p & (FLAG.C | FLAG.N | FLAG.Z)], [0xff, 0xf0, FLAG.N]);
  assert.deepEqual(shaCross.writes, [[0x0300, 0x03]]);
});

// A bus that refuses an access (CPU6502_ABORTABLE) gets the instruction back untouched: the
// registers as they were before it, its cycles and its count not added, PC on its opcode. An
// interrupt taken before it stands.
test('an instruction the bus refuses is wound back whole', { skip }, () => {
  const forms = [
    { bytes: [0xad, 0x00, 0xde] },            // LDA $DE00
    { bytes: [0xbd, 0x80, 0xdd], x: 0x80 },   // LDA $DD80,X, crossing into $DE00
    { bytes: [0x8d, 0x10, 0xdf] },            // STA $DF10
    { bytes: [0xee, 0x20, 0xde] },            // INC $DE20
    { bytes: [0xb1, 0x20], zp: [[0x20, 0x00], [0x21, 0xde]], y: 0x05 },  // LDA ($20),Y
    { bytes: [0xea], at: 0xde40 },            // NOP, fetched from $DE40
  ];
  const cases = [];
  for (let i = 0; i < 600; i++) {
    const f = forms[i % forms.length];
    const at = f.at ?? 0x1000 + ((i * 37) & 0x7ff);
    const irq = i % 5 === 0;
    const c = {
      seed: 0x6502 + i, pc: irq ? 0x0400 : at, a: (i * 7) & 0xff, x: f.x ?? (i * 11) & 0x7f, y: f.y ?? (i * 13) & 0xff,
      s: 0xf0, p: irq ? 0x20 : (0x20 | ((i * 3) & 0xcb)), irq: irq ? 1 : 0, nmi: 0,
      bytes: [...f.bytes.map((v, j) => [at + j, v]), ...(f.zp ?? [])],
    };
    if (irq) c.bytes.push([0xfffe, at & 0xff], [0xffff, at >> 8]);
    cases.push(c);
  }
  const ran = spawnSync(harness(), [], { input: cases.map((c) => `!${line(c)}`).join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  ran.stdout.trim().split('\n').forEach((out, i) => {
    const c = cases[i];
    const [stop, pc, a, x, y, s, p, cycles, instructions] = out.split(' ');
    const at = c.irq ? c.bytes.at(-2)[1] | c.bytes.at(-1)[1] << 8 : c.pc;
    const want = c.irq
      ? { pc: at, s: (c.s - 3) & 0xff, p: c.p | 0x24, cycles: 7 }
      : { pc: at, s: c.s, p: c.p | 0x20, cycles: 0 };
    assert.deepEqual(
      { stop, pc: parseInt(pc, 16), a: parseInt(a, 16), x: parseInt(x, 16), y: parseInt(y, 16), s: parseInt(s, 16), p: parseInt(p, 16),
        cycles: Number(cycles), instructions: Number(instructions) },
      { stop: 'aborted', a: c.a, x: c.x, y: c.y, instructions: 0, ...want },
      `case ${i}: ${line(c)}`);
  });
});
