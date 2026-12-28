// SPDX-License-Identifier: MIT
// TDrive's firmware glue (IO_Handlers/IOH_TDrive.c and IOH_TDriveAgent.c) built against host stand-ins and driven as the 6502 would
// drive it, through the IO1/IO2 handlers and the polling handler, on SD and USB card folders made here: tdrive_glue_harness.cpp (the
// TR+ build, with and without the DMA LOAD) and tdrive_glue_plain_harness.cpp (the plain TR: only the agent). The images it writes are
// read back with the tree's own disk reader (tdrive_bus_server.c), and so are the test images made, so neither c1541 nor a Commodore
// ROM is needed. Ported from teensyrom-tdrive's tests/fw_host (whose comparison with a KERNAL built from a stock ROM stays there).
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');
const TESTS = path.join(FIRMWARE_ROOT, 'tests');
const TDRIVE = path.join(FIRMWARE_ROOT, 'MinimalBoot/Common/tdrive');
const FLAGS = ['-std=gnu++17', '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-format-truncation', '-Werror', '-I', TDRIVE];

const inCi = !['', '0', 'false'].includes(process.env.CI ?? '');
const missingTool = ['cc', 'c++'].find((tool) => !commandExists(tool));
const skip = missingTool && !inCi && `${missingTool} is not on PATH`;
const opts = { skip, timeout: 600_000 };

let work;
test.after(() => { if (work) fs.rmSync(work, { recursive: true, force: true }); });
function dir() {
  if (work) return work;
  assert.equal(missingTool, undefined, 'CI installs every tool this test needs, so it must not skip there');
  work = fs.mkdtempSync(path.join(os.tmpdir(), 'tdrive-glue-'));
  return work;
}

function compile(compiler, args) {
  const built = spawnSync(compiler, args, { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stdout + built.stderr);
}

const built = {};
function build(name, source, extra = []) {
  if (built[name]) return built[name];
  const exe = path.join(dir(), name);
  compile('c++', [...FLAGS, ...extra, '-o', exe, path.join(TESTS, source)]);
  return (built[name] = exe);
}

function images() {
  if (built.images) return built.images;
  const exe = path.join(dir(), 'tdrive_bus_server');
  compile('cc', ['-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-o', exe, path.join(TESTS, 'tdrive_bus_server.c')]);
  return (built.images = exe);
}

const tool = (...args) => {
  const r = spawnSync(images(), args, { encoding: 'utf8' });
  assert.equal(r.status, 0, `tdrive_bus_server ${args.slice(0, 2).join(' ')}: ${r.stderr}`);
  return r.stdout;
};

const D64 = 174848;
const D71 = 349696;
const D81 = 819200;
const prg = (text) => Buffer.concat([Buffer.from([1, 8]), Buffer.isBuffer(text) ? text : Buffer.from(text, 'latin1')]);
const HELLO = prg(Buffer.concat(Array(5).fill(Buffer.from([...Array(256).keys()]))));

// a formatted image holding these PRG files ([NAME, Buffer], names in PETSCII capitals)
// (made under a plain name and moved into place: the request takes no spaces in a path)
function mk(file, size, name, id, files = []) {
  const tmp = path.join(dir(), 'image.tmp');
  tool('mkimg', tmp, String(size), name, id, ...files.flatMap(([n, data]) => [n, data.toString('hex') || '-']));
  fs.renameSync(tmp, file);
}

// the cards as teensyrom-tdrive's fw_host/run.py lays them out
function cards(root) {
  const sd = path.join(root, 'sdroot');
  const usb = path.join(root, 'usbroot');
  fs.mkdirSync(path.join(sd, 'SUB'), { recursive: true });
  fs.mkdirSync(usb);
  mk(path.join(sd, 'GAME.D64'), D64, 'GAMEDISK', 'GD', [['HELLO', HELLO]]);
  mk(path.join(sd, 'SUB/INNER.D64'), D64, 'INNER', 'IN');
  mk(path.join(usb, 'USB.D64'), D64, 'USBDISK', 'US');
  mk(path.join(sd, 'BIG.D81'), D81, 'BIGDISK', 'BD', [['H81', prg('d81!')]]);
  mk(path.join(sd, 'TWO.D71'), D71, 'TWODISK', 'TD', [['H71', prg('d71!')]]);
  // error tables (683 bytes after a 35-track image): BAD.D64 marks BADF's first sector 23 (byte 5); OKTAB.D64 all OK
  const bad = path.join(sd, 'BAD.D64');
  mk(bad, D64, 'BADDISK', 'BD', [['BADF', prg('B'.repeat(600))], ['GOODF', prg('good')]]);
  const img = fs.readFileSync(bad);
  const tab = Buffer.alloc(683, 1);
  tab[16 * 21] = 5;                           // 17/0: where the first file's first sector goes
  assert.deepEqual([img[(17 * 21 + 1) * 256 + 3], img[(17 * 21 + 1) * 256 + 4]], [17, 0], "BADF's first sector is 17/0");
  fs.writeFileSync(bad, Buffer.concat([img, tab]));
  const ok = path.join(sd, 'OKTAB.D64');
  mk(ok, D64, 'OKTAB', 'OK');
  fs.writeFileSync(ok, Buffer.concat([fs.readFileSync(ok), Buffer.alloc(683, 1)]));
  fs.writeFileSync(path.join(sd, '.HIDDEN'), 'x');
  fs.writeFileSync(path.join(sd, 'AVERYLONGFILENAME.PRG'), 'x');
  const lf = path.join(sd, 'Long Folder With A Long Name');   // aliases (teensyrom-tdrive docs/DESIGN.md 44)
  fs.mkdirSync(lf);
  mk(path.join(lf, 'The-Pumpkins-Breadbin-of-Horror-side1.D64'), D64, 'PUMPKINS1', 'P1');
  mk(path.join(lf, 'The-Pumpkins-Breadbin-of-Horror-side2.D64'), D64, 'PUMPKINS2', 'P2', [['SIDE2', prg('side two')]]);
  fs.writeFileSync(path.join(lf, 'a,b.prg'), prg('comma'));
  fs.writeFileSync(path.join(lf, 'Delete-Me-Long-Image-Name-x.d64'), 'x');   // DELETE-ME-^X.D64, for S:
  fs.writeFileSync(path.join(lf, 'Collide-AAAAAA-x-side1.prg'), prg('A'));   // both COLLID^SIDE1.PRG: dropped
  fs.writeFileSync(path.join(lf, 'Collide-BBBBBB-x-side1.prg'), prg('B'));
  fs.writeFileSync(path.join(lf, 'Shortname-xyz-ONE.prg'), prg('alias'));     // SHORTNAM^ONE.PRG, but a real file has that name
  fs.writeFileSync(path.join(lf, 'shortnam^one.prg'), prg('real'));
  const expect = path.join(root, 'hello.bin');
  fs.writeFileSync(expect, HELLO);
  return { sd, usb, expect };
}

// a harness run: its PASS / FAIL lines and exit status
function run(exe, args) {
  const r = spawnSync(exe, args, { encoding: 'utf8', maxBuffer: 1 << 26 });
  const lines = r.stdout.split('\n').filter(Boolean);
  const failed = lines.filter((l) => l.startsWith('FAIL'));
  assert.deepEqual(failed, [], `${path.basename(exe)}:\n${failed.join('\n')}`);
  assert.equal(r.status, 0, `${path.basename(exe)} exit ${r.status} after: ${lines.at(-1) ?? '(no output)'}\n${r.stderr}`);
  const passed = lines.filter((l) => l.startsWith('PASS')).length;
  assert.ok(passed > 100, `only ${passed} checks ran`);
  return passed;
}

const NO_STOCK = ['/nonexistent-kstock.bin', '/nonexistent-kpatched.bin'];   // no stock KERNAL: the image comparison is skipped

test('the glue compiles as C++ against the host stand-ins, also with TD_TRACE, TD_NO_TRACE and TD_ALLOC_HEAP', opts, () => {
  build('tdrive_glue', 'tdrive_glue_harness.cpp');
  for (const flag of ['-DTD_TRACE', '-DTD_NO_TRACE', '-DTD_ALLOC_HEAP']) {
    compile('c++', [...FLAGS, flag, '-fsyntax-only', path.join(TESTS, 'tdrive_glue_harness.cpp')]);
  }
});

test('the TR+ glue serves both cards, and what it writes reads back with the disk reader', opts, (t) => {
  const root = fs.mkdtempSync(path.join(dir(), 'trplus-'));
  const { sd, usb, expect } = cards(root);
  t.diagnostic(`${run(build('tdrive_glue', 'tdrive_glue_harness.cpp'), [sd, usb, expect, ...NO_STOCK])} checks pass`);
  const game = path.join(sd, 'GAME.D64');
  assert.match(tool('list', game), /^"NEWFILE" PRG/m, 'NEWFILE written to the SD image by the glue');
  assert.equal(tool('read', game, 'NEWFILE').trim(), prg('Q'.repeat(3000)).toString('hex'), 'NEWFILE intact on the image file');
  const made = path.join(sd, 'made.d81');
  assert.ok(fs.existsSync(made), 'N:MADE.D81 made the image');
  const listing = tool('list', made);
  assert.ok(listing.startsWith('"MADE') && listing.includes('3160 blocks free'), listing);
});

test('the TR+ glue without the DMA LOAD (TD_TEST_NO_DMA): every LOAD part through the window, the rest the same', opts, (t) => {
  const root = fs.mkdtempSync(path.join(dir(), 'nodma-'));
  const { sd, usb, expect } = cards(root);
  t.diagnostic(`${run(build('tdrive_glue_nodma', 'tdrive_glue_harness.cpp', ['-DTD_TEST_NO_DMA']), [sd, usb, expect, ...NO_STOCK])} checks pass`);
});

test('the plain TR (no Fab04_*): the glue and the agent', opts, () => {
  const root = fs.mkdtempSync(path.join(dir(), 'plain-'));
  const { sd } = cards(root);
  const exe = build('tdrive_glue_plain', 'tdrive_glue_plain_harness.cpp', ['-DPLAIN_TR']);
  const r = spawnSync(exe, [sd], { encoding: 'utf8' });
  const failed = r.stdout.split('\n').filter((l) => l.startsWith('FAIL'));
  assert.deepEqual(failed, []);
  assert.equal(r.status, 0, r.stdout.split('\n').filter(Boolean).at(-1));
  assert.ok(r.stdout.includes('PASS'), r.stdout);
});
