// SPDX-License-Identifier: MIT
// The listing tokenizer always; the model on the C64's ROMs where they are installed: the sine
// plot draws the same bitmap natively and on BasicEmu.h, hooked or not, and no hook hands back.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../lib/toolchain.mjs';
import { crunch, tokenize } from './basic-tokenize.mjs';
import { findRoms, prepare, SINE_PLOT, ALL_HOOKS } from './emu-model.mjs';

const bytes = (text) => [...text].map((c) => c.charCodeAt(0));
const ROOT = path.resolve(import.meta.dirname, '../..');

test('crunch tokenizes keywords outside strings, REM and DATA, as the ROM does', () => {
  assert.deepEqual(crunch('poke 53265,peek(53265)or32'),
    [0x97, 0x20, ...bytes('53265,'), 0xc2, ...bytes('(53265)'), 0xb0, ...bytes('32')]);
  assert.deepEqual(crunch('for i=8192 to 16191'), [0x81, 0x20, 0x49, 0xb2, ...bytes('8192 '), 0xa4, 0x20, ...bytes('16191')]);
  assert.deepEqual(crunch('fort=1'), [0x81, 0x54, 0xb2, 0x31], 'FOR wins over the variable T');
  assert.deepEqual(crunch('?"to":rem to'), [0x99, 0x22, 0x54, 0x4f, 0x22, 0x3a, 0x8f, 0x20, 0x54, 0x4f]);
  assert.deepEqual(crunch('data to,"a:b":to'), [0x83, 0x20, 0x54, 0x4f, 0x2c, 0x22, 0x41, 0x3a, 0x42, 0x22, 0x3a, 0xa4]);
  assert.deepEqual(crunch('A'), [0xc1], 'uppercase is shifted PETSCII');
});

test('tokenize links the lines from $0801 and ends with a zero link', () => {
  const prg = tokenize('10 end\n20 goto 10\n');
  assert.deepEqual([...prg], [0x01, 0x08, 0x07, 0x08, 10, 0, 0x80, 0, 0x10, 0x08, 20, 0, 0x89, 0x20, 0x31, 0x30, 0, 0, 0]);
  assert.throws(() => tokenize('64000 end'), /over 63999/);
});

const roms = findRoms();
const skip = (!commandExists('cc') && 'cc is not on PATH') || (!roms && 'no C64 ROMs (install VICE with its ROMs, or set C64_BASIC_ROM, C64_KERNAL_ROM and C64_CHARGEN_ROM)');

test('the sine plot is the same bitmap natively and on BasicEmu, hooked or not', { skip }, () => {
  const run = prepare(roms, fs.readFileSync(SINE_PLOT, 'utf8'));
  const native = run({ native: true });
  const plain = run({ speed: 20, hooks: 0 });
  const hooked = run({ speed: 20, hooks: ALL_HOOKS });
  assert.ok(native.jiffies > 1500, `the native plot took ${native.jiffies} jiffies`);
  assert.equal(plain.bitmap, native.bitmap);
  assert.equal(hooked.bitmap, native.bitmap);
  assert.equal(hooked.screen, native.screen);
  // SinePlot has no arrays: the array search and the index multiply are ARRAYS's
  assert.ok(hooked.hookCalls.filter((n, i) => i !== 12 && i !== 13).every((n) => n > 0), `a routine was never hooked: ${hooked.hookCalls}`);
  assert.deepEqual(hooked.hookNative, hooked.hookNative.map(() => 0));
  assert.ok(hooked.instructions < plain.instructions / 2);
});

// Arrays of each type, a variable table longer than a page, and spaces for CHRGET to skip
const ARRAYS = `10 dim a(20),b%(5,7),c$(9)
20 for i=0 to 20:a(i)=i*i/3:next
30 for i=0 to 5:for j=0 to 7:b%(i,j)=i*8+j:next:next
40 for i=0 to 9:c$(i)=chr$(65+i)+str$(i):next
50 v0=1:v1=2:v2=3:v3=4:v4=5:v5=6:v6=7:v7=8:v8=9:v9=10
60 w0=1:w1=2:w2=3:w3=4:w4=5:w5=6:w6=7:w7=8:w8=9:w9=10
70 x0=1:x1=2:x2=3:x3=4:x4=5:x5=6:x6=7:x7=8:x8=9:x9=10
80 y0=1:y1=2:y2=3:y3=4:y4=5:y5=6:y6=7:y7=8:y8=9:y9=10
90 s=0:for i=0 to 20 : s = s + a( i ) :next:print s
100 t=0:for i=0 to 5:for j=0 to 7:t=t+b%(i,j)*(y9-v0):next:next:print t
110 for i=0 to 9:print c$(i);:next:print
120 print v0+w1+x2+y3+v9*w9*x9*y9
130 poke 828,1
140 goto 140
`;

test('a program of arrays and many variables prints the same natively and hooked', { skip }, () => {
  const run = prepare(roms, ARRAYS);
  const native = run({ native: true });
  const plain = run({ speed: 20, hooks: 0 });
  const hooked = run({ speed: 20, hooks: ALL_HOOKS });
  assert.equal(plain.screen, native.screen);
  assert.equal(hooked.screen, native.screen);
  assert.ok(hooked.hookCalls.slice(11).every((n) => n > 0), `a loop was never hooked: ${hooked.hookCalls}`);
  assert.deepEqual(hooked.hookNative, hooked.hookNative.map(() => 0));
  assert.ok(hooked.instructions < plain.instructions / 2, `${hooked.instructions} instructions hooked, ${plain.instructions} not`);
});

test("BasicEmu.h's loop and CHRGET hooks leave the 6502 and RAM as the ROM does, cycle for cycle", { skip }, () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hook-equiv-'));
  const exe = path.join(dir, 'hook_equiv');
  const built = spawnSync('cc', ['-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-o', exe, path.join(import.meta.dirname, 'hook_equiv.c')],
    { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const files = ['basic', 'kernal'].map((name) => {
    const file = path.join(dir, `${name}.bin`);
    fs.writeFileSync(file, roms[name]);
    return file;
  });
  const ran = spawnSync(exe, files, { encoding: 'utf8' });
  const lines = ran.stdout.trim().split('\n');
  assert.deepEqual(lines.filter((l) => !l.startsWith('ok ')), []);
  assert.equal(lines.length, 4);
  assert.equal(ran.status, 0, ran.stderr);
});

test('the jiffy clock keeps the C64\'s time at every speed', { skip }, () => {
  const run = prepare(roms, fs.readFileSync(SINE_PLOT, 'utf8'));
  // the KERNAL's PAL timer A latch, $4025: one IRQ every 16422 cycles
  for (const options of [{ native: true }, { speed: 10 }, { speed: 40 }]) {
    const r = run(options);
    // a jiffy either side for where RUN and the end fall in the period
    assert.ok(Math.abs(r.runJiffies - r.runCycles / 16422) <= 1.5, `${JSON.stringify(options)}: ${r.runJiffies} jiffies in ${r.runCycles} cycles`);
  }
});

test("the firmware's copy of SinePlot is SinePlot.bas tokenized", () => {
  const header = fs.readFileSync(path.join(ROOT, 'Source/Teensy/BasicAccel/SinePlotPrg.h'), 'utf8');
  const embedded = [...header.matchAll(/0x([0-9a-f]{2})/g)].map((m) => parseInt(m[1], 16));
  assert.deepEqual(embedded, [...tokenize(fs.readFileSync(SINE_PLOT, 'utf8'))],
    'regenerate it: node tools/basic-accel/basic-tokenize.mjs tools/basic-accel/SinePlot.bas SinePlot.prg, then ' +
    'node tools/bin2header.mjs -t PROGMEM -n SinePlotPrg -o Source/Teensy/BasicAccel/SinePlotPrg.h SinePlot.prg');
});

test("EmuBench expects the bitmap the model draws with the TR+ benchmark's options", { skip }, () => {
  const source = fs.readFileSync(path.join(ROOT, 'Source/C64/EmuBench/source/EmuBench.asm'), 'utf8');
  const expected = parseInt(/^Expected = \$([0-9a-f]{8})/m.exec(source)[1], 16);
  const run = prepare(roms, fs.readFileSync(SINE_PLOT, 'utf8'));
  for (const hooks of [0, ALL_HOOKS]) {
    const r = run({ speed: 1, read: 0, write: 0, hook: 0, hooks });
    assert.equal(r.bitmap, expected, `hooks ${hooks}`);
  }
});

test('a live run shows the plot on a second C64: its bitmap and screen, in bitmap mode', { skip }, () => {
  const source = fs.readFileSync(path.join(ROOT, 'Source/C64/EmuBench/source/EmuBench.asm'), 'utf8');
  const expected = parseInt(/^Expected = \$([0-9a-f]{8})/m.exec(source)[1], 16);
  const run = prepare(roms, fs.readFileSync(SINE_PLOT, 'utf8'));
  const r = run({ speed: 1, read: 0, write: 0, hook: 0, hooks: ALL_HOOKS, live: true });
  assert.equal(r.bitmap, expected);
  assert.equal(r.live.bitmap, r.bitmap);
  assert.equal(r.live.screen, r.screen);
  assert.equal(r.live.unseen, 0, 'live writes outside the screen, the bitmap, the VIC and color RAM');
  assert.ok(r.live.d011 & 0x20, `$D011 = ${r.live.d011}: not bitmap mode`);
  assert.ok(r.live.d018 & 0x08, `$D018 = ${r.live.d018}: the bitmap is not at $2000`);
  assert.equal(r.dirtyLeft > 0, true, 'what the VIC does not show stays on the Teensy');
});

test('a program caught at RUN runs on the Teensy from the C64 as it was, and hands back at READY', { skip }, () => {
  const source = fs.readFileSync(path.join(ROOT, 'Source/C64/EmuBench/source/EmuBench.asm'), 'utf8');
  const expected = parseInt(/^Expected = \$([0-9a-f]{8})/m.exec(source)[1], 16);
  const sine = fs.readFileSync(SINE_PLOT, 'utf8').replace('120 goto 120', '120 end');
  const r = prepare(roms, sine)({ hooks: ALL_HOOKS, resume: true });
  assert.equal(r.status, 0);
  assert.equal(r.pc, 0xa480);
  assert.equal(r.bitmap, expected, 'the plot on the C64 once it has its CPU back');
  assert.equal(r.done, 1);
  assert.equal(r.dirtyLeft, 0);
  assert.ok(r.fetched < 48, `${r.fetched} pages fetched: the bitmap's are written before they are read`);

  const printed = prepare(roms, '10 print "hello"\n20 for i=1 to 3:print i*1.5:next\n')({ resume: true });
  assert.match(printed.text, /RUN *\nHELLO *\n 1\.5 *\n 3 *\n 4\.5 *\n *\nREADY\./);
});

test('a resumed run goes through SYS into machine code and back, and stops at what the 6510 must run', { skip }, () => {
  const poke = (bytes) => `10 for i=0 to ${bytes.length - 1}:read b:poke 49152+i,b:next\n20 data ${bytes.join(',')}\n`;
  // LDA #42 / STA $0428 / RTS
  const sys = prepare(roms, `${poke([0xa9, 42, 0x8d, 0x28, 0x04, 0x60])}30 sys 49152:print peek(1064)\n`)({ resume: true });
  assert.equal(sys.status, 0);
  assert.match(sys.text, /\n 42 *\n/);
  // LDA #7 / JAM: the 6510 takes over at the JAM with A as the program left it
  const jam = prepare(roms, `${poke([0xa9, 7, 0x02])}30 sys 49152\n`)({ resume: true });
  assert.equal(jam.status, 2);
  assert.equal(jam.pc, 0xc002);
  assert.equal(jam.a, 7);
  assert.equal(jam.port, 0x37);
  assert.equal(jam.dirtyLeft, 0);
});

test('a resumed run leaves the cartridge port and the serial bus to the 6510, from the instruction that reaches them', { skip }, () => {
  const poke = (bytes) => `10 for i=0 to ${bytes.length - 1}:read b:poke 49152+i,b:next\n20 data ${bytes.join(',')}\n`;
  // LDX #5 / LDA #7 / LDX $DE00: handed back on the LDX, with X as it was before it
  const io1 = prepare(roms, `${poke([0xa2, 5, 0xa9, 7, 0xae, 0x00, 0xde])}30 sys 49152\n`)({ resume: true });
  assert.equal(io1.status, 2);
  assert.equal(io1.pc, 0xc004);
  assert.deepEqual([io1.a, io1.x], [7, 5]);
  assert.equal(io1.dirtyLeft, 0);
  // INC $DF80, a read-modify-write in IO2
  const io2 = prepare(roms, `${poke([0xee, 0x80, 0xdf])}30 sys 49152\n`)({ resume: true });
  assert.equal(io2.status, 2);
  assert.equal(io2.pc, 0xc000);
  // BASIC's PEEK of IO1: the ROM's own instruction is handed over
  const peek = prepare(roms, '10 a=peek(56832)\n')({ resume: true });
  assert.equal(peek.status, 2);
  assert.ok(peek.pc >= 0xa000 && peek.pc < 0xc000, `$${peek.pc.toString(16)}`);
  // LDA $DD00 / ORA #$08 / STA $DD00 raises ATN; LDA $DD00 / AND #$FC / STA $DD00 switches the VIC's bank and runs here
  const atn = prepare(roms, `${poke([0xad, 0x00, 0xdd, 0x09, 0x08, 0x8d, 0x00, 0xdd, 0x60])}30 sys 49152\n`)({ resume: true });
  assert.equal(atn.status, 2);
  assert.equal(atn.pc, 0xc005);
  const bank = prepare(roms, `${poke([0xad, 0x00, 0xdd, 0x29, 0xfc, 0x8d, 0x00, 0xdd, 0x60])}30 sys 49152\n`)({ resume: true });
  assert.equal(bank.status, 0);
});

test('STOP on the C64 breaks a resumed run back to READY', { skip }, () => {
  const r = prepare(roms, '10 goto 10\n')({ resume: true, stop: true });
  assert.equal(r.status, 0);
  assert.match(r.text, /BREAK IN 10/);
});
