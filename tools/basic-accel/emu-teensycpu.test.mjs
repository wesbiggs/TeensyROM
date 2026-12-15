// SPDX-License-Identifier: MIT
// emu_teensycpu.c on the C64's ROMs, where they are installed: the TDrive KERNAL boots on
// BasicEmu.h, and its drive answers from C, so a LOAD from device 8 never leaves the emulator.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../lib/toolchain.mjs';
import { tokenize } from './basic-tokenize.mjs';
import { findRoms, prepare, SINE_PLOT } from './emu-model.mjs';

const roms = findRoms();
const skip = (!commandExists('cc') && 'cc is not on PATH') || (!roms && 'no C64 ROMs (install VICE with its ROMs, or set C64_BASIC_ROM, C64_KERNAL_ROM and C64_CHARGEN_ROM)');

const VIO_FLOAD_OPEN = 9;
const VIO_FLOAD_DMA = 17;
const listing = fs.readFileSync(SINE_PLOT, 'utf8');
const prg = tokenize(listing);

let files;
function setup() {
  if (files) return files;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'emu-teensycpu-'));
  const exe = path.join(dir, 'emu_teensycpu');
  const built = spawnSync('cc', ['-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-o', exe, path.join(import.meta.dirname, 'emu_teensycpu.c')],
    { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const args = ['basic', 'kernal', 'chargen'].map((name) => {
    const file = path.join(dir, `${name}.bin`);
    fs.writeFileSync(file, roms[name]);
    return file;
  });
  const program = path.join(dir, 'sine.prg');
  fs.writeFileSync(program, prg);
  files = { exe, args: [...args, program] };
  return files;
}

function run(...options) {
  const { exe, args } = setup();
  const ran = spawnSync(exe, [...args, ...options], { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return JSON.parse(ran.stdout);
}

test('LOAD"SINE",8 and RUN draw the same plot as the program put in memory', { skip }, () => {
  const direct = prepare(roms, listing)({ speed: 20 });
  const loaded = run();
  assert.equal(loaded.end, 'done', loaded.screen.join('\n'));
  assert.equal(loaded.bitmap, direct.bitmap);
  assert.equal(loaded.basicEnd, 0x801 + prg.length - 2, 'VARTAB is where LOAD left it');
  // the open, then a block of the window per command: the KERNAL loads the file through the mailbox, not the serial bus
  const blocks = Math.ceil(prg.length / 128);
  assert.deepEqual(loaded.commandsBy, { [VIO_FLOAD_OPEN]: 1, [VIO_FLOAD_DMA]: blocks });
});

test('with a DMA host the load is one command, written straight into the emulated RAM', { skip }, () => {
  const loaded = run('--dma');
  assert.equal(loaded.end, 'done', loaded.screen.join('\n'));
  assert.equal(loaded.bitmap, run().bitmap);
  assert.deepEqual(loaded.commandsBy, { [VIO_FLOAD_OPEN]: 1, [VIO_FLOAD_DMA]: 1 });
  assert.equal(loaded.dmaBytes, prg.length, 'the program without its load address, and the 2-byte end pointer into $AE/$AF');
});

// The firmware hands the emulator the program the TR menu launched: put in memory at the first READY., then RUN
test('a program put in memory at the first READY. runs as a loaded one does, with no mailbox command', { skip }, () => {
  const put = run('--put', '--line', 'RUN');
  assert.equal(put.end, 'done', put.screen.join('\n'));
  assert.equal(put.bitmap, run().bitmap);
  assert.equal(put.basicEnd, 0x801 + prg.length - 2);
  assert.equal(put.commands, 0);
});

test('a file the disk does not have is ?FILE NOT FOUND, from the drive', { skip }, () => {
  const ran = run('--line', 'LOAD"X",8');
  assert.equal(ran.end, 'ready');
  assert.deepEqual(ran.screen.slice(-3), ['SEARCHING FOR X', '?FILE NOT FOUND  ERROR', 'READY.']);
  assert.deepEqual(ran.commandsBy, { [VIO_FLOAD_OPEN]: 1 });
});

test('the directory lists the disk', { skip }, () => {
  const ran = run('--line', 'LOAD"$",8', '--line', 'LIST');
  assert.equal(ran.end, 'ready');
  assert.deepEqual(ran.screen.slice(-4), ["0 'EMU             ' TR 2A", "2    'SINE'             PRG", '662 BLOCKS FREE.', 'READY.']);
});

// The ROM's PAL test reads whether the VIC passed line 311 since CINT set its compare; at 20 times the C64's speed CINT
// ends in the same frame. The firmware stores what the TR measured instead (TeensyCPUSetPal), here PAL as the model is.
test('a boot faster than the C64 finds PAL through TeensyCPUSetPal, where the ROM\'s own test finds NTSC', { skip }, () => {
  assert.equal(run('--line', 'PRINT').pal, 1);
  assert.equal(run('--line', 'PRINT', '--no-pal-fix').pal, 0);
});

// The patched cold start asks for the TR menu once it reads both ID registers. The boot itself must not (every run above
// reached READY.), and a SYS 64738 from BASIC must, as it does under the TDrive handler.
test('the boot reaches BASIC, and SYS 64738 then asks for the TR menu', { skip }, () => {
  const ran = run('--line', 'SYS64738');
  assert.equal(ran.end, 'menu');
  assert.deepEqual(ran.screen.slice(-2), ['READY.', 'SYS64738']);
});
