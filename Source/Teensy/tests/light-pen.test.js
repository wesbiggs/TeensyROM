// SPDX-License-Identifier: MIT
// IOH_LightPen's bus job (LightPenJob.h) on a simulated C64 bus, frame after frame: it has to
// make the VIC-II latch where it aims, once a frame, without leaving CIA1's port changed.
// The simulated VIC follows what VICE x64sc measures for a CIA1 write after the $D012 change.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'light_pen_harness.cpp');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'light-pen-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

// frames: [{ frame, x, y, aimX, aimY } | { frame, none: true }], plus the summary values
function run(args) {
  const ran = spawnSync(harness(), args.map(String), { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  const frames = [];
  const summary = {};
  for (const line of ran.stdout.split(/\r?\n/).filter(Boolean)) {
    const f = line.match(/^frame (\d+) (?:latch (\d+) (\d+) aim (\d+) (\d+)|none)$/);
    if (f) {
      frames.push(f[2] === undefined ? { frame: +f[1], none: true }
        : { frame: +f[1], x: +f[2], y: +f[3], aimX: +f[4], aimY: +f[5] });
      continue;
    }
    const [key, ...rest] = line.split(' ');
    summary[key] = rest;
  }
  return { frames, summary };
}

// The first frames go to the first job's start and to the lead adapting to how late the DMA's
// safe starts come; the harness reports the bus hold after the same 20 frames.
const SETTLE = 20;
const afterFirst = (frames) => frames.slice(SETTLE);

test('aims land on the latch table VICE x64sc measures on a 6569, a cycle late for a DMA strike', { skip }, () => {
  // a CIA1 write 12 and 50 cycles after $D012 changes latched $02 and $9A; 4 units a cycle between.
  //  A TR+ strike by DMA latched 8 pixels right of that on a real C64, so it goes a cycle earlier
  for (const x of [2, 6, 0x9a]) assert.deepEqual(run(['pal', x, 150, 1]).summary.aim, [String(x), '150']);
  // between two cycles it takes the nearer, rounding up
  assert.deepEqual(run(['pal', 100, 150, 1]).summary.aim, ['102', '150']);
  // past the right end the aim stops at the last strike it allows, 3 cycles from the end of the
  //  line, which latches as a CPU write a cycle later would
  assert.deepEqual(run(['pal', 0xee, 150, 1]).summary.aim, [String(4 * 61 - 46), '150']);
  // pen X runs unwrapped: the left border's edge, before X wraps to 0, is negative, and latches W - 6
  assert.deepEqual(run(['pal', -6, 150, 1]).summary.aim, [String(252 - 6), '150']);
  assert.deepEqual(run(['ntsc', -6, 150, 1]).summary.aim, [String(256 - 6), '150']);
  for (const f of afterFirst(run(['pal', -6, 150, 40, 'den']).frames)) assert.deepEqual([f.x, f.y], [246, 150]);
});

for (const standard of ['pal', 'ntsc']) {
  test(`${standard}: with the pen held still every frame latches where it aims, and CIA1's port is put back`, { skip }, () => {
    for (const [x, line] of [[100, 150], [14, 60], [170, 200], [50, 2]]) {
      for (const seed of [1, 2, 3]) {
        const { frames, summary } = run([standard, x, line, 80, 'seed', seed, 'den']);
        for (const f of afterFirst(frames)) {
          assert.ok(!f.none, `frame ${f.frame} latched nothing (x ${x} line ${line} seed ${seed})`);
          assert.deepEqual([f.x, f.y], [f.aimX, f.aimY], `frame ${f.frame}`);
        }
        assert.deepEqual(summary.ddrb, ['00', 'prb', '00']);
        assert.deepEqual(summary.nosync, ['0']);
        // a bad line comes every 8 lines across the text area, and the safe start waits for one.  For
        //  the top border a read-only loop's last start is the frame before's last bad line, so the
        //  lead grows to reach back to it: the bus is held up to the longest lead
        const most = line < 60 ? (120 + 2) * 65 : 10 * 65;
        assert.ok(+summary.settledhold[0] <= most, `held the bus ${summary.settledhold[0]} cycles`);
      }
    }
  });
}

test('a top-border aim latches every frame, and an interrupt a few lines before it shortens the hold', { skip }, () => {
  // the job counts lines from its sync, which can come late in the frame before: the count wraps
  const { frames, summary } = run(['pal', 50, 2, 80, 'seed', 1, 'den', 'irq', 300]);
  for (const f of afterFirst(frames)) assert.deepEqual([f.x, f.y], [f.aimX, f.aimY], `frame ${f.frame}`);
  assert.ok(+summary.settledhold[1] < 20 * 63, `held the bus ${summary.settledhold[1]} cycles on average`);
});

test('on a bad line the strike moves one line down, at the same X', { skip }, () => {
  // yscroll 3: line 131 ($83) is a bad line, and the VIC holds the bus across the visible part of it
  const { frames } = run(['pal', 60, 131, 80, 'den', 'yscroll', 3]);
  for (const f of afterFirst(frames)) {
    if (f.none) continue;  // the lead still finding its length
    assert.deepEqual([f.x, f.y], [f.aimX, f.aimY + 1], `frame ${f.frame}`);
  }
  assert.ok(afterFirst(frames).filter((f) => !f.none).length >= 55);
  // a line that is not a bad line is struck where aimed
  for (const f of afterFirst(run(['pal', 60, 132, 80, 'den', 'yscroll', 3]).frames)) {
    assert.deepEqual([f.x, f.y], [f.aimX, f.aimY]);
  }
});

test('lines from 256 latch their low 8 bits, as $D014 has no ninth', { skip }, () => {
  for (const f of afterFirst(run(['pal', 30, 280, 60, 'irq', 270]).frames)) assert.deepEqual([f.x, f.y], [30, 280 - 256]);
});

test('a program driving port B (DDRB not $00) is left alone: no strike and no write', { skip }, () => {
  const { frames, summary } = run(['pal', 30, 100, 10, 'ddrb', 0xff]);
  assert.ok(frames.every((f) => f.none));
  assert.deepEqual(summary.struck, ['0']);
  assert.deepEqual(summary.ddrb, ['ff', 'prb', '5a']);
});

test('the button: the jobs press port 1 left (DDRB bit 2, PRB 0) and strikes still latch every frame', { skip }, () => {
  for (const standard of ['pal', 'ntsc']) {
    const { frames, summary } = run([standard, 100, 150, 60, 'seed', 3, 'den', 'button']);
    for (const f of afterFirst(frames)) {
      assert.ok(!f.none, `${standard} frame ${f.frame} latched nothing`);
      assert.deepEqual([f.x, f.y], [f.aimX, f.aimY], `${standard} frame ${f.frame}`);
    }
    assert.deepEqual(summary.ddrb, ['04', 'prb', '00']);
    assert.deepEqual(summary.skipped, ['0']);
  }
  // let go: DDRB goes back to $00, and the strikes go on
  const { frames, summary } = run(['pal', 100, 150, 60, 'seed', 3, 'den', 'button', 'release', 30]);
  assert.deepEqual(summary.ddrb, ['00', 'prb', '00']);
  for (const f of frames.slice(32)) assert.deepEqual([f.x, f.y], [f.aimX, f.aimY], `frame ${f.frame}`);
});

test('the button: a program that set DDRB bit 2 itself is left alone', { skip }, () => {
  const { frames, summary } = run(['pal', 30, 100, 10, 'ddrb', 0x04, 'button']);
  assert.ok(frames.every((f) => f.none));
  assert.deepEqual(summary.struck, ['0']);
  assert.deepEqual(summary.ddrb, ['04', 'prb', '5a']);
});

test('the button with the pen up: pressed and let go on a free port, a program\'s port left alone', { skip }, () => {
  const sb = (...a) => spawnSync(harness(), ['setbutton', ...a.map(String)], { encoding: 'utf8' }).stdout.trim();
  assert.equal(sb('0x00', '0xff', '0x04', '0x00'), 'left 04 ddrb 04 prb 00');   // press: PRB cleared first
  assert.equal(sb('0x04', '0x00', '0x00', '0x04'), 'left 00 ddrb 00 prb 00');   // let go of its own press
  assert.equal(sb('0x04', '0x5a', '0x00', '0x00'), 'left 00 ddrb 04 prb 5a');   // the program's $04: untouched
  assert.equal(sb('0xff', '0x5a', '0x04', '0x04'), 'left 00 ddrb ff prb 5a');   // a program took port B: not ours any more
  assert.equal(sb('0x00', '0x5a', '0x00', '0x04'), 'left 00 ddrb 00 prb 5a');   // the program put DDRB back: nothing to do
  assert.equal(sb('0x00', '0xff', '0x04', '0x00', 'balow', 500), 'left 00 ddrb 00 prb ff');  // no bus: try later
  // the up line (a pen whose button is joystick up), and a mode change in the middle of a press
  assert.equal(sb('0x00', '0xff', '0x01', '0x00'), 'left 01 ddrb 01 prb 00');
  assert.equal(sb('0x04', '0x00', '0x01', '0x04'), 'left 01 ddrb 01 prb 00');
});

test('the button on the up line: strikes still latch every frame, and DDRB holds bit 0', { skip }, () => {
  const { frames, summary } = run(['ntsc', 100, 150, 60, 'seed', 2, 'den', 'up']);
  for (const f of afterFirst(frames)) assert.deepEqual([f.x, f.y], [f.aimX, f.aimY], `frame ${f.frame}`);
  assert.deepEqual(summary.ddrb, ['01', 'prb', '00']);
  assert.deepEqual(summary.skipped, ['0']);
});

test('a pen that moves every frame still latches where it aimed whenever it latches', { skip }, () => {
  for (const standard of ['pal', 'ntsc']) {
    const { frames } = run([standard, 0, 0, 300, 'move', 'den', 'seed', 7, 'quickstart']);
    const latched = frames.filter((f) => !f.none);
    assert.ok(latched.length > frames.length * 0.8, `${standard}: only ${latched.length} of ${frames.length} frames latched`);
    for (const f of latched) {
      // a bad line moves it one line down, and can hold the strike one cycle (4 units) late
      assert.ok(f.y === f.aimY || f.y === (f.aimY + 1) % 256, `${standard} frame ${f.frame} y ${f.y} aimed ${f.aimY}`);
      assert.ok(f.x === f.aimX || (f.x === f.aimX + 4 && f.y === f.aimY), `${standard} frame ${f.frame} x ${f.x} aimed ${f.aimX}`);
    }
  }
});

test('dithering: the latch alternates either side of the aim, so averaging reads gets it to 2 pixels', { skip }, () => {
  for (const standard of ['pal', 'ntsc']) {
    for (const x of [100, 101, 102, 103, 50, 51]) {
      const { frames, summary } = run([standard, x, 150, 61, 'dither', 'seed', 4, 'den']);
      assert.deepEqual(summary.aim, [String(x), '150'], 'the register reports the aim itself');
      const xs = afterFirst(frames).map((f) => {
        assert.ok(!f.none, `${standard} x ${x}: frame ${f.frame} latched nothing`);
        assert.equal(f.y, 150);
        return f.x;
      });
      for (const v of xs) assert.ok(Math.abs(v - x) < 4, `${standard} x ${x}: latched ${v}, a strike step away at most`);
      const mean = (a) => a.reduce((t, v) => t + v, 0) / a.length;
      // any 8 reads in a row average to the aim exactly; any 5 within 8/5 pixels (0.8 units)
      for (let i = 0; i + 8 <= xs.length; i++) assert.equal(mean(xs.slice(i, i + 8)), x, `${standard} x ${x} at ${i}`);
      for (let i = 0; i + 5 <= xs.length; i++) assert.ok(Math.abs(mean(xs.slice(i, i + 5)) - x) <= 0.8, `${standard} x ${x} at ${i}`);
    }
  }
});

test('with dithering off an aim between strike steps latches the nearer step every frame', { skip }, () => {
  for (const f of afterFirst(run(['pal', 101, 150, 40, 'den']).frames)) assert.equal(f.x, 102);
});

test('the DMA\'s safe start can come lines late: the job asks early enough and waits on the bus', { skip }, () => {
  // a read-only loop: with the screen on, the start waits for the next bad line; with an
  // interrupt, for its pushes
  for (const args of [['pal', 100, 150, 200, 'den'], ['ntsc', 100, 150, 200, 'den'],
                      ['pal', 100, 280, 200, 'irq', 270], ['pal', 100, 60, 200, 'irq', 30],
                      ['pal', 30, 280, 200, 'irq', 270, 'den']]) {
    const { frames, summary } = run(args);
    const settled = afterFirst(frames);
    const latched = settled.filter((f) => !f.none);
    assert.ok(latched.length >= settled.length - 2, `${args.join(' ')}: ${settled.length - latched.length} frames missed`);
    for (const f of latched) assert.deepEqual([f.x, f.y], [f.aimX, f.aimY], `${args.join(' ')} frame ${f.frame}`);
    assert.deepEqual(summary.stuck, ['0'], args.join(' '));
  }
});

test('a read-only loop with the screen off and no interrupt gets no strike rather than a start that could cut off a CPU write', { skip }, () => {
  // the firmware's own safe start would assert after 5000 reads, and the next cycle could be a
  // write the CPU makes anyway: the handler waits for a write or BA instead, and gives up after 100 mS
  for (const standard of ['pal', 'ntsc']) {
    const { frames, summary } = run([standard, 100, 150, 100]);
    assert.ok(frames.every((f) => f.none));
    assert.deepEqual(summary.struck, ['0']);
    assert.ok(+summary.stuck[0] >= 10, `${standard}: stuck ${summary.stuck[0]}`);
    assert.deepEqual(summary.ddrb, ['00', 'prb', '5a']);  // never touched
  }
});

test('sprite fetches across the line start: the job syncs on a line before them and counts through', { skip }, () => {
  // a crosshair sprite on the pen's line: sprite 0-2 fetches end just before a line's first cycle
  // (BA low in cycles 54-61 from the sync cycle), sprites 3-7 straddle it (0-9)
  for (const [from, to] of [[54, 59], [54, 61], [0, 9]]) {
    const { frames } = run(['pal', 100, 150, 200, 'den', 'sprite', 140, 21, from, to, 'seed', 3]);
    const settled = afterFirst(frames);
    const latched = settled.filter((f) => !f.none);
    assert.ok(latched.length >= settled.length - 4, `sprite BA ${from}-${to}: ${settled.length - latched.length} frames missed`);
    for (const f of latched) assert.deepEqual([f.x, f.y], [f.aimX, f.aimY]);
  }
});

function touch(args) {
  const ran = spawnSync(harness(), ['touch', ...args.map(String)], { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  const out = { target: [], default: [], calibrated: [] };
  for (const line of ran.stdout.trim().split('\n')) {
    const [key, ...rest] = line.split(' ');
    if (key === 'target') out.target[+rest[0]] = rest.slice(1).map(Number);
    else if (key === 'usable') out.usable = rest[0] === '1';
    else if (key === 'saved') out.saved = rest.map(Number);
    else out[key].push(rest.map(Number));
  }
  return out;
}

test('a touch panel\'s range stands for the whole frame until it is calibrated', { skip }, () => {
  // PAL: the pen's X runs -6 to 198 ($D013 units, unwrapped), lines 16 to 299 are on screen
  const pal = touch(['pal', 0, 4095, 0, 4095, 0, 0, 4095, 4095]);
  assert.deepEqual(pal.default, [[-6, 16], [198, 299]]);
  const ntsc = touch(['ntsc', 0, 1023, 0, 599, 0, 0, 1023, 599]);
  assert.deepEqual(ntsc.default, [[-6, 22], [206, 262]]);
});

test('two calibration touches map a picture that does not fill the panel', { skip }, () => {
  // a converter that shows the frame inset: pen X -6..198 at panel 100..900, lines 16..299 at 50..550.
  //  The targets (32,76) and (151,225), inside the text window where a sprite shows, land at
  //  about (249,156) and (716,419)
  const t = touch(['pal', 0, 1023, 0, 599, 'cal', 249, 156, 716, 419, 500, 300, 100, 50, 900, 550]);
  assert.deepEqual(t.target, [[32, 76], [151, 225]]);
  assert.ok(t.usable);
  const near = ([x, y], [ex, ey]) => Math.abs(x - ex) <= 1 && Math.abs(y - ey) <= 1;
  for (const [got, want] of [[t.calibrated[0], [96, 158]], [t.calibrated[1], [-6, 16]], [t.calibrated[2], [198, 299]]]) {
    assert.ok(near(got, want), `calibrated ${got} for ${want}`);
  }
  // uncalibrated, the same picture is off by up to 20 lines and 20 units
  assert.ok(!near(t.default[1], [-6, 16]));
  // two touches in the same spot give nothing to map from, and are not used
  assert.equal(touch(['pal', 0, 1023, 0, 599, 'cal', 500, 300, 505, 302]).usable, false);
});

test('a calibration saved in 4 bytes lands within a $D013 step and a line or two of the full one', { skip }, () => {
  // the HAMTYSAN panel's range, the picture inset as in the test above
  const args = ['pal', 0, 16383, 0, 9599, 'cal', 3988, 2500, 11467, 6714];
  const pos = [8011, 4800, 1601, 800, 14406, 8798, 3988, 2500, 11467, 6714];
  const full = touch([...args, ...pos]);
  const saved = touch([...args, 'saved', ...pos]);
  assert.ok(saved.usable);
  full.calibrated.forEach(([x, y], i) => {
    const [sx, sy] = saved.calibrated[i];
    assert.ok(Math.abs(sx - x) <= 1 && Math.abs(sy - y) <= 2, `saved ${[sx, sy]} for ${[x, y]}`);
  });
  // two touches in the same spot still give nothing to map from
  assert.equal(touch(['pal', 0, 16383, 0, 9599, 'cal', 8000, 4800, 8010, 4805, 'saved']).usable, false);
});

test('the touch reader takes a HAMTYSAN panel\'s touch screen and its own mouse, through USBHost_t36\'s descriptor walk', { skip }, () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'light-pen-touch-'));
  const bin = path.join(dir, 'touch');
  const source = path.join(import.meta.dirname, 'light_pen_touch_test.cpp');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', bin, source], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const ran = spawnSync(bin, [], { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  assert.deepEqual(ran.stdout.trim().split('\n'), [
    // its touch screen, and its absolute mouse as the same device's; a mouse on another device is left alone
    'claim digitizer 000d0004 touch',
    'claim digitizer 000d000e none',
    'claim vendor ff0a00ff none',
    'claim panelmouse 00010002 touch',
    'claim realmouse 00010002 mouse',
    'after touch: down 1 x 8192 y 4800 range 0-16383 0-9599',
    // the first finger steers, whatever the second does
    'after twofingers: down 1 x 100 y 9000 range 0-16383 0-9599',
    // a hybrid-mode report after the first holds other fingers: not used
    'after hybridlater: no event',
    // the last finger lifting: count 0, tip up
    'after lift: down 0 x 100 y 9000 range 0-16383 0-9599',
    // a panel in mouse mode: button 1 is the tip, at the same ranges
    'after mousedown: down 1 x 16383 y 0 range 0-16383 0-9599',
    'after mouseup: down 0 x 16383 y 0 range 0-16383 0-9599',
    // the host's touches: a panel's reports at 0-65535, present only while its finger is down
    'host present 0',
    'after hostdown: down 1 x 32768 y 49152 range 0-65535 0-65535',
    'host present 1',
    'after hostup: down 0 x 32768 y 49152 range 0-65535 0-65535',
    'host present 0',
    'host swipe up 1',
  ]);
});
