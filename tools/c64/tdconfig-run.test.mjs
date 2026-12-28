// SPDX-License-Identifier: MIT
// TDrive Config (Source/C64/TDriveConfig/tdconfig.asm, from its committed header) run on the host 6502, with kernal-sim.mjs
// answering its KERNAL calls, against a model of the drive. The model follows tdrive/tdrive.c and IOH_TDrive.c: "!CONFIG[,W]" and
// "!STATE" host text files, "$path" listings by path (which do not change what is mounted), "CD:" with paths, the error channel,
// and the rule that closing channel 15 closes every channel of the unit. This tests the program's logic, screen layout and keys,
// not the channel code. Ported from teensyrom-tdrive's tests/test_tdconfig.py.
import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { loadPrg } from './settings-sim.mjs';
import { C64 } from './kernal-sim.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const PRG = loadPrg(path.join(root, 'Source/Teensy/TRMenuFiles/ROMs/tdconfig.prg.h'));

const UP = 145;
const DOWN = 17;
const RET = 13;
const DEL = 20;
const LEFTARROW = 95;
const IMG = Buffer.from('d64');
const bytes = (s) => Buffer.from(s, 'latin1');
const pad2 = (n) => String(n).padStart(2, '0');

class Chan {
  constructor(kind, dev, data = Buffer.alloc(0), name = '') {
    Object.assign(this, { kind, dev, data, pos: 0, name });
  }
}

class Unit {
  constructor(title, files) {
    this.title = title;
    this.files = { ...files };               // lower-case absolute path -> Buffer, or null for a folder
    this.mounted = null;
    this.cwd = '';
    this.status = '00, OK,00,00';
  }
}

class FakeDrive {
  constructor(sd, usb = null) {
    this.units = new Map([[8, new Unit('SD', sd)]]);
    if (usb !== null) this.units.set(9, new Unit('USB', usb));
    this.chans = new Map();
    this.st = 0;
    this.log = [];
    this.colours = null;                      // the TR menu's colour line for "!STATE" (null: a firmware without it)
    this.closedAll = 0;
  }

  unit(dev) { return this.units.get(dev); }

  children(u, folder) {
    folder = folder.replace(/\/+$/, '');
    return Object.keys(u.files).sort().flatMap((p) => {
      const i = p.lastIndexOf('/');
      const name = p.slice(i + 1);
      return p.slice(0, i) === folder && name && !name.startsWith('.') ? [[name, u.files[p]]] : [];
    });
  }

  static basLine(blocks, text) { return Buffer.concat([Buffer.from([1, 4, blocks & 255, blocks >> 8]), text, Buffer.from([0])]); }

  listing(u, folder) {
    const parts = [Buffer.from([1, 4])];
    const head = (u.title + ':' + (folder || '/')).toUpperCase().padEnd(16).slice(0, 16);
    parts.push(FakeDrive.basLine(0, bytes(`\x12"${head}" 08 2A`)));
    for (const [name, v] of this.children(u, folder)) {
      const n = name.toUpperCase();
      if (n.length > 16) continue;
      const kind = v === null ? 'DIR' : n.at(-4) === '.' && ['D64', 'D71', 'D81'].includes(n.slice(-3)) ? n.slice(-3) : 'PRG';
      const blocks = v === null ? 0 : Math.floor((v.length + 253) / 254);
      const lead = ' '.repeat(blocks < 10 ? 3 : blocks < 100 ? 2 : blocks < 1000 ? 1 : 0);
      parts.push(FakeDrive.basLine(blocks, bytes(`${lead}"${n}"${' '.repeat(16 - n.length)} ${kind} `)));
    }
    parts.push(FakeDrive.basLine(0, bytes('BLOCKS FREE.             ')), Buffer.from([0, 0]));
    return Buffer.concat(parts);
  }

  setStatus(u, code, msg = '') { u.status = `${pad2(code)},${msg ? ' ' + msg : ' OK'},00,00`; }

  command(dev, text) {
    const u = this.unit(dev);
    const t = text.replace(/^\r+|\r+$/g, '');
    this.log.push([dev, t]);
    if (t.toUpperCase().startsWith('CD:')) {
      const arg = t.slice(3);
      if (arg === '/') { u.mounted = null; u.cwd = ''; return this.setStatus(u, 0); }
      if (arg === '_') {
        if (u.mounted) u.mounted = null;
        else if (u.cwd) u.cwd = u.cwd.slice(0, u.cwd.lastIndexOf('/'));
        return this.setStatus(u, 0);
      }
      const p = arg.toLowerCase();
      if (!(p in u.files)) return this.setStatus(u, 62, 'FILE NOT FOUND');
      if (u.files[p] === null) { u.mounted = null; u.cwd = p; }
      else { u.mounted = p; u.cwd = p.slice(0, p.lastIndexOf('/')); }
      return this.setStatus(u, 0);
    }
    return this.setStatus(u, 31, 'SYNTAX ERROR');
  }

  // ---- what the simulator calls ----
  open(lf, dev, sa, name) {
    if (!this.units.has(dev)) throw new Error(`device not present ${dev}`);
    if (this.chans.has(lf)) throw new Error(`FILE OPEN lf=${lf}`);
    const u = this.unit(dev);
    const none = () => this.chans.set(lf, new Chan('none', dev, undefined, String(sa)));
    const read = (data) => { this.chans.set(lf, new Chan('r', dev, data, String(sa))); this.setStatus(u, 0); };
    if (sa === 15) {
      this.chans.set(lf, new Chan('cmd', dev));
      if (name) this.command(dev, name);
      return;
    }
    if ([...this.chans.values()].some((c) => c.dev === dev && c.name === String(sa))) throw new Error(`secondary ${sa} busy on ${dev}`);
    if (name.startsWith('$')) {
      const spec = name.slice(1).toLowerCase();
      if (spec.includes('/')) {
        const folder = spec !== '/' ? spec.replace(/\/+$/, '') : '';
        if (folder && !(folder in u.files)) { this.setStatus(u, 62, 'FILE NOT FOUND'); return none(); }
        return read(this.listing(u, folder));
      }
      return read(this.listing(u, u.cwd));
    }
    if (name.startsWith('!')) {
      const [base, flag = ''] = [name.split(',')[0], name.split(',').slice(1).join(',')];
      if (base === '!STATE') {
        if (flag.toUpperCase() === 'W') { this.setStatus(u, 26, 'WRITE PROTECT ON'); return none(); }
        const text = (u.mounted ?? '').toUpperCase() + '\r' + (u.cwd.toUpperCase() || '/') + '\r' + (this.colours === null ? '' : this.colours + '\r');
        return read(bytes(text));
      }
      if (base === '!CONFIG') {
        if (flag.toUpperCase() === 'W') {
          const c = new Chan('w', dev, undefined, String(sa));
          c.target = '/tdrive-config.txt';
          this.chans.set(lf, c);
          u.files['/tdrive-config.txt'] = Buffer.alloc(0);
          return this.setStatus(u, 0);
        }
        const data = u.files['/tdrive-config.txt'];
        if (data === undefined) { this.setStatus(u, 62, 'FILE NOT FOUND'); return none(); }
        return read(bytes(data.toString('latin1').replaceAll('\r', '').replaceAll('\n', '\r').toUpperCase()));
      }
    }
    this.setStatus(u, 62, 'FILE NOT FOUND');
    return none();
  }

  close(lf) {
    const c = this.chans.get(lf);
    if (!c) return;
    this.chans.delete(lf);
    if (c.kind === 'cmd') {                   // closing channel 15 closes everything on the unit
      for (const [k, v] of [...this.chans]) if (v.dev === c.dev) this.chans.delete(k);
      this.closedAll++;
    }
  }

  get(lf) {
    const c = this.chans.get(lf);
    if (!c || c.kind !== 'r' || c.pos >= c.data.length) { this.st = 66; return 13; }
    const b = c.data[c.pos++];
    this.st = c.pos >= c.data.length ? 64 : 0;
    return b;
  }

  getline(lf) {
    const c = this.chans.get(lf);
    if (c.kind !== 'cmd') throw new Error('status read from a data channel');
    const u = this.unit(c.dev);
    const s = u.status;
    this.setStatus(u, 0);
    return s;
  }

  put(lf, text) {
    const c = this.chans.get(lf);
    if (c.kind === 'cmd') this.command(c.dev, text);
    else if (c.kind === 'w') {
      const u = this.unit(c.dev);
      u.files[c.target] = Buffer.concat([u.files[c.target], bytes(text.replaceAll('\r', '\n').toLowerCase())]);
    } else throw new Error('write to a read channel');
  }
}

const makeSd = () => ({
  '/games': null, '/games/zork.d64': Buffer.concat(Array(100).fill(IMG)), '/games/sub': null, '/games/sub/deep.d64': IMG,
  '/util': null, '/util/tools.d64': IMG, '/big.d81': IMG, '/readme.txt': bytes('hello'), '/.tdrive': bytes('/big.d81'),
  '/ninechars_ok.d64': IMG,
});

const CONFIG = '# my disks\r\n/GAMES/ZORK.D64, 5, 2\r\n/UTIL/TOOLS.D64,7\r\n\r\n/BIG.D81\r\n/GONE/NOWHERE.D64, 2, 9\r\n'.toLowerCase();
const range = (n) => [...Array(n).keys()];
const ENTRY = /^[> ][* ]\s*(\d+) (\S+)\s+(\d+)\s+(\d+)x$/;

// One run of TDrive Config with its drive: the helpers the cases use
class Run {
  constructor({ sd, usb, cfg = CONFIG, usbCfg = null, devs = [8, 9], mounted = null, fast = true } = {}) {
    const files = sd ?? makeSd();
    if (cfg !== null) files['/tdrive-config.txt'] = bytes(cfg);
    let ufiles = null;
    if (usb !== false && devs[1]) {
      ufiles = { '/usb.d64': IMG, '/disks': null, '/disks/a.d64': IMG };
      if (usbCfg !== null) ufiles['/tdrive-config.txt'] = bytes(usbCfg);
    }
    this.drive = new FakeDrive(files, ufiles);
    if (mounted) {
      const u = this.drive.units.get(8);
      u.mounted = mounted;
      u.cwd = mounted.slice(0, mounted.lastIndexOf('/'));
    }
    this.b = new C64(PRG, this.drive, { mem: { 56854: devs[0], 56855: devs[1], 53280: 14, 53281: 6, 646: 14 }, fast });
    assert.equal(this.b.run(), 'key');
  }

  static with(drive, opts) {
    const r = Object.create(Run.prototype);
    r.drive = drive;
    r.b = new C64(PRG, drive, opts);
    return r;
  }

  keys(...k) {
    this.b.press(...k);
    const r = this.b.run();
    assert.equal(r, 'key', 'program ended: ' + this.b.screen.text());
    assert.equal(this.b.screen.scrolled, 0, 'the screen scrolled:\n' + this.b.screen.text());
    return this.b.screen;
  }

  row(r) { return this.b.screen.row(r); }
  rows(from, to) { return range(to - from).map((i) => this.row(from + i)); }
  entry(r) { return this.row(r).match(ENTRY)?.slice(1) ?? null; }
  entryHead(r) { return (this.entry(r) ?? []).slice(0, 2); }
  config(dev = 8) { return (this.drive.units.get(dev).files['/tdrive-config.txt'] ?? Buffer.alloc(0)).toString('latin1'); }
  order() { return this.config().split('\n').filter((l) => l.startsWith('/')).map((l) => l.split(',')[0]); }

  colorsAt(r, text) {
    const c = this.row(r).indexOf(text);
    assert.ok(c >= 0, `${text} on row ${r}: ${this.row(r)}`);
    const s = this.b.screen;
    return [[...new Set(range(text.length).map((i) => s.col[r][c + i]))], [...new Set(range(text.length).map((i) => s.rev[r][c + i]))]];
  }

  // reversed blank cells after column 28 on row r: the entry's colour cell
  colourCells(r, after = 28) { return range(40).filter((c) => c > after && this.b.screen.rev[r][c] && this.b.screen.ch[r][c] === ' '); }
}

const pad = (n) => ' '.repeat(n);

test('first screen', () => {
  const t = new Run({ mounted: '/games/zork.d64' });
  assert.ok(t.row(0).includes('TDrive Config'));
  assert.equal(t.row(1), 'SD  8: /games/zork.d64');
  assert.equal(t.row(2), 'USB 9: (Nothing mounted)');
  assert.equal(t.row(3), 'List: SD (4 entries)' + pad(8) + 'Alt: 1 tap');
  assert.match(t.row(4), /^>\*\s+1 \/games\/zork\.d64\s+5\s+2x$/);
  assert.match(t.row(5), /^ {2}\s*2 \/util\/tools\.d64\s+7\s+1x$/);
  assert.deepEqual(t.entryHead(6), ['3', '/big.d81']);
  assert.deepEqual(t.entryHead(7), ['4', '/gone/nowhere.d64']);
  assert.equal(t.row(8), '');
  assert.equal(t.row(20), 'Ready. Alt: 1 tap = SD, 2 taps = USB');
  assert.equal(t.row(21), 'Return Mount B Browse+Mount U Unmount');
  assert.equal(t.row(23), 'T SD/USB list R Refresh Q Exit to menu');
  // the colour cell: reverse, in colour 5 (green) for entry 1
  const cells = t.colourCells(4, -1);
  assert.ok(cells.length && cells.slice(-2).every((c) => t.b.screen.col[4][c] === 5), JSON.stringify(cells));
});

test('colour codes', () => {
  const t = new Run();
  for (const [r, col] of [[4, 5], [5, 7], [6, 1]]) {
    const cells = t.colourCells(r);
    assert.ok(cells.length && cells.every((c) => t.b.screen.col[r][c] === col), JSON.stringify([r, cells]));
  }
});

test('menu colours: the TR menu defaults without the colour line', () => {
  const t = new Run({ mounted: '/games/zork.d64' });
  assert.deepEqual([t.b.mem[53280], t.b.mem[53281]], [4, 0]);
  assert.deepEqual(t.colorsAt(0, 'TDrive Config'), [[4], [true]]);
  assert.deepEqual([t.b.mem[0x0427], t.b.mem[0xd827]], [0xa0, 4], "the banner's last column");
  assert.deepEqual(t.colorsAt(21, 'Return'), [[7], [true]]);        // a key: reverse, option colour
  assert.deepEqual(t.colorsAt(21, ' Mount'), [[14], [false]]);      // what it does: sources colour
  assert.deepEqual(t.colorsAt(1, 'SD  8:'), [[7], [true]]);         // the shown unit
  assert.deepEqual(t.colorsAt(2, 'USB 9:'), [[14], [false]]);
  assert.deepEqual(t.colorsAt(1, '/games/zork.d64'), [[13], [false]]);
  assert.deepEqual(t.colorsAt(4, '/games/zork.d64'), [[13], [true]]);   // the path on the cursor
  assert.deepEqual(t.colorsAt(5, '/util/tools.d64'), [[13], [false]]);
  assert.deepEqual(t.colorsAt(3, 'Alt: 1 tap'), [[10], [false]]);
  assert.deepEqual(t.colorsAt(20, 'Ready.'), [[10], [false]]);      // messages: time colour
});

test('menu colours: from the third "!STATE" line', () => {
  const drive = new FakeDrive({ ...makeSd(), '/tdrive-config.txt': bytes(CONFIG) });
  drive.colours = '6E1F3C5';                  // background 6, border 14, banner 1, time 15, option 3, sources 12, name 5
  const t = Run.with(drive, { mem: { 56854: 8, 56855: 0 } });
  assert.equal(t.b.run(), 'key');
  assert.deepEqual([t.b.mem[53280], t.b.mem[53281]], [14, 6]);
  assert.deepEqual(t.colorsAt(0, 'TDrive Config'), [[1], [true]]);
  assert.deepEqual(t.colorsAt(22, '+/-'), [[3], [true]]);
  assert.deepEqual(t.colorsAt(22, ' Reorder'), [[12], [false]]);
  assert.deepEqual(t.colorsAt(4, '/games/zork.d64'), [[5], [true]]);
  assert.deepEqual(t.colorsAt(20, 'Ready.'), [[15], [false]]);
  const cells = t.colourCells(4);
  assert.ok(cells.length && cells.every((c) => t.b.screen.col[4][c] === 5), "the entry's own colour stays its own");
  t.keys('a');                                // the browser: names in the name colour, types in the sources colour
  const r = range(8).map((i) => 4 + i).find((i) => t.row(i).includes('DIR'));
  assert.deepEqual(t.colorsAt(r, 'DIR'), [[12], [false]]);
  assert.deepEqual(t.colorsAt(21, 'Return'), [[3], [true]]);
});

test('menu colours: a partial line is ignored', () => {
  const drive = new FakeDrive({ ...makeSd(), '/tdrive-config.txt': bytes(CONFIG) });
  drive.colours = '6E1';                      // not all seven: the defaults stay
  const t = Run.with(drive, { mem: { 56854: 8, 56855: 0 } });
  assert.equal(t.b.run(), 'key');
  assert.deepEqual([t.b.mem[53280], t.b.mem[53281]], [4, 0]);
});

test('cursor and mount', () => {
  const t = new Run();
  t.keys(DOWN);
  assert.ok(t.row(5).startsWith('>') && t.row(4).startsWith(' '));
  t.keys(RET);                                // mount entry 2
  assert.equal(t.drive.units.get(8).mounted, '/util/tools.d64');
  assert.equal(t.row(1), 'SD  8: /util/tools.d64');
  assert.equal(t.row(20), 'Mounted');
  assert.ok(t.row(5).startsWith('>*'));
  t.keys(UP, UP);                             // stays on the first entry
  assert.ok(t.row(4).startsWith('>'));
  t.keys(DOWN, DOWN, DOWN, RET);              // entry 4 does not exist
  assert.ok(t.row(20).startsWith('Error 62'), t.row(20));
  assert.equal(t.drive.units.get(8).mounted, '/util/tools.d64');
});

test('unmount', () => {
  const t = new Run({ mounted: '/big.d81' });
  t.keys('u');
  assert.equal(t.drive.units.get(8).mounted, null);
  assert.equal(t.row(20), 'Unmounted');
  assert.equal(t.row(1), 'SD  8: (Nothing mounted)');
  t.keys('u');
  assert.equal(t.row(20), 'Nothing mounted');
  assert.deepEqual(t.drive.log.map(([, c]) => c).filter((c) => c.toUpperCase() === 'CD:_'), ['CD:_'], 'a second U must not climb out of the folder');
});

test('delete and move', () => {
  const t = new Run();
  t.keys('d');
  assert.ok(t.row(20).startsWith('Delete entry 1?'));
  t.keys('n');
  assert.equal(t.config(), CONFIG);           // nothing written
  t.keys(DOWN, '+');                          // entry 2 moves down
  assert.deepEqual(t.order(), ['/games/zork.d64', '/big.d81', '/util/tools.d64', '/gone/nowhere.d64']);
  assert.equal(t.config().split('\n')[0], '# my disks');   // comments stay in place
  assert.ok(t.entryHead(6).join() === '3,/util/tools.d64' && t.row(6).startsWith('>'), t.row(6));
  t.keys('-');                                // back up: the cursor follows the entry
  assert.deepEqual(t.order(), ['/games/zork.d64', '/util/tools.d64', '/big.d81', '/gone/nowhere.d64']);
  t.keys('-');
  assert.equal(t.order()[0], '/util/tools.d64');
  t.keys('-');                                // already first: nothing happens
  t.keys('d', 'y');
  assert.deepEqual(t.order(), ['/games/zork.d64', '/big.d81', '/gone/nowhere.d64']);
  assert.equal(t.row(20), 'Saved');
  assert.ok(t.row(3).startsWith('List: SD (3 entries)'));
  t.keys(DOWN, DOWN, DOWN, DOWN);
  t.keys('d', 'y', 'd', 'y', 'd', 'y');
  assert.deepEqual(t.order(), []);
  assert.equal(t.row(3), 'List: SD (0 entries)' + pad(8) + 'Alt: 1 tap');
  t.keys('d', 'e', RET);                      // on an empty list these do nothing
  assert.equal(t.row(4), '');
});

test('add through the browser', () => {
  const t = new Run({ mounted: '/big.d81' });
  t.keys('a');
  assert.equal(t.row(3), 'Browse: /');
  let names = t.rows(4, 12);
  assert.ok(names.some((n) => n.includes('games') && n.includes('DIR')) && names.some((n) => n.includes('big.d81') && n.includes('D81')), names.join('|'));
  assert.ok(!names.some((n) => n.includes('readme')), 'plain files are not listed');
  assert.ok(t.row(4).startsWith('>'));
  const idx = names.findIndex((n) => n.includes('games'));
  t.keys(...Array(idx).fill(DOWN), RET);      // into GAMES
  assert.equal(t.row(3), 'Browse: /games');
  assert.ok(t.row(4).trim().startsWith('>') && t.row(4).includes('..'));
  assert.equal(t.drive.units.get(8).mounted, '/big.d81', 'browsing must not change the mounted image');
  names = t.rows(5, 9);
  const sub = names.findIndex((n) => n.includes('sub'));
  t.keys(...Array(sub + 1).fill(DOWN), RET);  // into GAMES/SUB
  assert.equal(t.row(3), 'Browse: /games/sub');
  t.keys(DOWN, RET);                          // DEEP.D64
  assert.ok(t.row(23).startsWith('Color 0-15: 1'), t.row(23));
  t.keys(DEL, '1', '2', RET);
  assert.ok(t.row(23).startsWith('Flashes 0-20: 1'), t.row(23));
  t.keys(DEL, '4', RET);
  assert.equal(t.config().split('\n').at(-2), '/games/sub/deep.d64, 12, 4');
  assert.equal(t.row(20), 'Saved');
  assert.equal(t.row(3), 'List: SD (5 entries)' + pad(8) + 'Alt: 1 tap');
  assert.ok(t.row(8).startsWith('>'), 'cursor on the new entry: ' + t.row(8));
  assert.equal(t.drive.units.get(8).mounted, '/big.d81');
});

test('browse up and cancel', () => {
  const t = new Run();
  t.keys('a', DOWN, RET);                     // into the first directory
  assert.ok(t.row(3).startsWith('Browse: /'), t.row(3));
  t.keys(RET);                                // ".." goes back to the root
  assert.equal(t.row(3), 'Browse: /');
  t.keys(LEFTARROW);
  assert.ok(t.row(0).includes('TDrive Config') && t.row(3).startsWith('List:'));
  assert.equal(t.config(), CONFIG);
});

test('browse and mount any image', () => {
  const t = new Run();
  t.keys('b');
  const k = t.rows(4, 12).findIndex((n) => n.includes('big.d81'));
  t.keys(...Array(k).fill(DOWN), RET);
  assert.equal(t.drive.units.get(8).mounted, '/big.d81');
  assert.equal(t.row(1), 'SD  8: /big.d81');
  assert.equal(t.row(20), 'Mounted');
  assert.equal(t.config(), CONFIG, 'mounting from the browser does not touch the list');
});

// ---- the browser's listings in 128-byte blocks (FLOAD_OPEN / FLOAD_BLK), OPEN + CHRIN when those are not answered ----
function browseScreens({ sd, fast = true, path: keys = [] } = {}) {
  const t = new Run({ sd, fast });
  t.keys('b', ...keys);
  return [t, t.rows(1, 25)];
}

test('browser: listings read in blocks', () => {
  const [t, rows] = browseScreens();
  assert.ok(t.b.fastOpens >= 1 && t.b.fastBlocks >= 1);
  assert.ok(rows.some((r) => r.includes('big.d81')), rows.join('|'));
  assert.ok(![...t.drive.chans.values()].some((c) => c.dev === 8 && c.name === '0'), 'no channel left open');
});

test('browser: falls back to byte reads', () => {
  const [, fast] = browseScreens({ path: [DOWN, RET] });
  const [t, slow] = browseScreens({ fast: false, path: [DOWN, RET] });
  assert.equal(t.b.fastBlocks, 0);
  assert.deepEqual(fast, slow);
});

test('browser: a big folder', () => {
  const sd = makeSd();
  sd['/many'] = null;
  for (let i = 0; i < 400; i++) sd[`/many/prog${String(i).padStart(3, '0')}.prg`] = bytes('x');   // what the browser skips
  for (let i = 0; i < 150; i++) sd[`/many/disk${String(i).padStart(3, '0')}.d64`] = IMG;          // more than it keeps (MAXB = 100)
  const [t, fast] = browseScreens({ sd, path: [DOWN, DOWN, RET] });
  assert.ok(t.row(3).startsWith('Browse: /many'), t.row(3));
  assert.ok(fast.some((r) => r.includes('disk000.d64')));
  const n = t.drive.listing(t.drive.units.get(8), '/many').length;
  assert.ok(t.b.fastBlocks <= 2 + Math.ceil(n / 128) + 2, 'one block per 128 bytes (root and /many)');
  const [, slow] = browseScreens({ sd, fast: false, path: [DOWN, DOWN, RET] });
  assert.deepEqual(fast, slow);
});

test('browser: the folder is gone', () => {
  for (const fast of [true, false]) {
    const t = new Run({ fast });
    t.keys('b');
    delete t.drive.units.get(8).files['/games'];   // gone between the listing and the RETURN
    t.keys(DOWN, RET);
    assert.equal(t.row(20), 'Cannot list: file not found', String(fast));   // the drive's 62, from the error channel either way
  }
});

test('edit', () => {
  const t = new Run();
  t.keys('e');
  assert.ok(t.row(23).startsWith('Path(?=browse): /games/zork.d64'), t.row(23));
  for (let i = 0; i < 'zork.d64'.length; i++) t.keys(DEL);
  t.keys(...'ZORK2.D64', RET);
  assert.ok(t.row(23).startsWith('Color 0-15: 5'));
  t.keys(DEL, '9', RET);
  t.keys(DEL, '0', RET);                      // 0 flashes = silent but valid
  assert.equal(t.config().split('\n')[1], '/games/zork2.d64, 9, 0');
  assert.equal(t.config().split('\n')[0], '# my disks');
  t.keys('e', LEFTARROW);                     // cancel keeps everything
  assert.equal(t.config().split('\n')[1], '/games/zork2.d64, 9, 0');
  t.keys('e', ...Array(30).fill(DEL), 'X', RET);   // not a path
  assert.equal(t.row(20), 'Path must start with /');
  t.keys('e', ...Array(30).fill(DEL), '?', RET);   // browse for a new path
  assert.ok(t.row(3).startsWith('Browse'));
  t.keys(LEFTARROW);
});

test('bad numbers are ignored', () => {
  const t = new Run();
  t.keys('e', RET, '9', '9', RET);            // colour 99: kept (5)
  t.keys('9', '9', RET);
  assert.equal(t.config().split('\n')[1], '/games/zork.d64, 5, 2');
});

test('toggle to USB', () => {
  const t = new Run({ usbCfg: '/usb.d64, 3, 3\n/disks/a.d64\n' });
  t.keys('t');
  assert.equal(t.row(3), 'List: USB (2 entries)' + pad(7) + 'Alt: 2 taps');
  assert.deepEqual(t.entryHead(4), ['1', '/usb.d64']);
  t.keys(RET);
  assert.equal(t.drive.units.get(9).mounted, '/usb.d64');
  assert.equal(t.row(2), 'USB 9: /usb.d64');
  assert.equal(t.drive.units.get(8).mounted, null);
  t.keys('d', 'y');
  assert.equal(t.config(9), '/disks/a.d64\n');
  assert.equal(t.config(8), CONFIG);
  t.keys('t');
  assert.equal(t.row(3), 'List: SD (4 entries)' + pad(8) + 'Alt: 1 tap');
});

test('no USB drive', () => {
  const t = new Run({ devs: [8, 0] });
  assert.equal(t.row(2), 'USB  : No drive');
  t.keys('t');
  assert.equal(t.row(20), 'No drive on that unit');
  assert.equal(t.row(3), 'List: SD (4 entries)' + pad(8) + 'Alt: 1 tap');
});

test('only USB', () => {
  const t = new Run({ devs: [0, 9], usbCfg: '/usb.d64\n' });
  assert.equal(t.row(1), 'SD   : No drive');
  assert.equal(t.row(3), 'List: USB (1 entries)' + pad(7) + 'Alt: 2 taps');
  t.keys(RET);
  assert.equal(t.drive.units.get(9).mounted, '/usb.d64');
});

test('no drive at all', () => {
  const t = Run.with(new FakeDrive({}), { mem: { 56854: 0, 56855: 0 } });
  assert.equal(t.b.run(), 'end');
  assert.ok(t.b.screen.text().includes('not active'));
});

test('a missing config file, then the first entry creates it', () => {
  const t = new Run({ cfg: null });
  assert.equal(t.row(3), 'List: SD (0 entries)' + pad(8) + 'Alt: 1 tap');
  t.keys('a');                                // browse + add creates the file
  const k = t.rows(4, 12).findIndex((n) => n.includes('big.d81'));
  t.keys(...Array(k).fill(DOWN), RET, DEL, '2', RET, DEL, '3', RET);
  assert.equal(t.config(), '/big.d81, 2, 3\n');
});

test('parser cases', () => {
  const cfg = ('  /A/B,C.D64 , 3 , 4  \r\n/NO/NUMBERS.D64\r\n/ONE.D64, 99\r\n/TOOMANY.D64, 1, 99\r\n/COMMA,IN,NAME.D64,6\r\n'
    + 'not a path\r\n#/commented.d64\r\n/SPACED.D64 ,12,0\r\n').toLowerCase();
  const t = new Run({ cfg });
  const got = t.rows(4, 12).filter((r) => r.trim()).map((r) => r.match(/^.. *(\d+) (\S+) +(\d+) +(\d+)x$/)?.slice(1));
  assert.deepEqual(got, [
    ['1', '/a/b,c.d64', '3', '4'], ['2', '/no/numbers.d64', '1', '1'], ['3', '/one.d64', '3', '1'],
    ['4', '/toomany.d64', '1', '20'], ['5', '/comma,in,name.d64', '6', '1'], ['6', '/spaced.d64', '12', '0']]);
});

test('lines it does not parse survive a save', () => {
  const t = new Run();
  t.keys('-', 'd', 'n');                      // no change
  t.keys('+');                                // entry 1 swaps with 2
  const text = t.config();
  assert.ok(text.includes('# my disks\n'));
  assert.equal(text.split('\n\n').length - 1, 1, 'the blank line stays');
});

test('long names and many entries', () => {
  const lines = range(32).map((i) => `/DIR${pad2(i)}/IMAGE_${pad2(i)}.D64,${i % 16},${i % 5}\n`).join('').toLowerCase();
  const t = new Run({ cfg: lines });
  assert.equal(t.row(3), 'List: SD (32 entries)' + pad(7) + 'Alt: 1 tap');
  t.keys(...Array(31).fill(DOWN));
  assert.ok(t.row(19).startsWith('>'), 'last visible row after scrolling: ' + t.row(19));
  assert.deepEqual(t.entryHead(19), ['32', '/dir31/image_31.d64']);
  t.keys('a');                                // full
  assert.equal(t.row(20), 'List is full');
  t.keys(UP, ...Array(20).fill(UP));
  assert.ok(t.row(4).startsWith('>') || t.row(4).split(/\s+/)[1] === '1');
});

test('refresh shows a mount done elsewhere', () => {
  const t = new Run();
  t.drive.units.get(8).mounted = '/util/tools.d64';   // the Alt button switched the disk meanwhile
  t.keys('r');
  assert.equal(t.row(1), 'SD  8: /util/tools.d64');
  assert.ok(t.row(5).startsWith(' *'));
});

test('Q returns to the TR menu', () => {
  const t = new Run();
  t.b.press('q');
  assert.equal(t.b.run(), 'menu');            // VIO_MENU written: the Teensy resets into its menu
  assert.equal(t.drive.chans.size, 0, 'every file closed first');
});

test('Q without an answer returns to BASIC', () => {
  const drive = new FakeDrive({ ...makeSd(), '/tdrive-config.txt': bytes(CONFIG) });
  const t = Run.with(drive, { mem: { 56854: 8, 56855: 0, 53280: 14, 53281: 6, 646: 14 }, menuAnswer: false });
  assert.equal(t.b.run(), 'key');
  t.b.press('q');
  assert.equal(t.b.run(), 'end');
  assert.deepEqual([t.b.mem[53280], t.b.mem[53281], t.b.mem[646]], [14, 6, 14]);
  assert.equal(t.drive.chans.size, 0);
  assert.equal(t.b.screen.lower, false, 'upper case again for BASIC');
  assert.ok(t.b.screen.text().includes('BYE'));
});

test('lower-case screen', () => {
  const t = new Run();
  assert.ok(t.b.screen.lower);
  assert.equal(t.row(0), pad(13) + 'TDrive Config');
  t.keys('a');
  assert.ok(t.rows(4, 12).some((r) => r.includes('DIR')), 'listing types in capitals');
});

test('uses the numbers the menu probe left', () => {
  // the TR menu probed the bus before the launch (a real drive at 8): $DE16 already says 9, and nothing is probed again
  const drive = new FakeDrive({ ...makeSd(), '/tdrive-config.txt': bytes(CONFIG) });
  drive.units = new Map([[9, drive.units.get(8)]]);
  const t = Run.with(drive, { mem: { 56854: 9, 56855: 0 } });
  const probes = [];
  t.b.traps[0xffb1] = () => { probes.push(t.b.cpu.a); };
  assert.equal(t.b.run(), 'key');
  assert.deepEqual(probes, []);
  assert.deepEqual(t.b.scans, [], 'no bus scan of its own under the KERNAL build');
  assert.equal(t.row(1), 'SD  9: (Nothing mounted)');
  t.keys(RET);
  assert.equal(t.drive.units.get(9).mounted, '/games/zork.d64');
});

// ---- the TDrive agent: registers at $DF40, IO1 is the agent's code ----
function agent({ real = [], usb = true } = {}) {
  const drive = new FakeDrive({ ...makeSd(), '/tdrive-config.txt': bytes(CONFIG) }, usb ? { '/usb.d64': IMG } : null);
  const t = Run.with(drive, { mem: { 56854: 8, 56855: usb ? 9 : 0, 53280: 14, 53281: 6, 646: 14 }, layout: 'agent', real });
  assert.equal(t.b.run(), 'key', t.b.screen.text());
  assert.ok(t.b.ioWrites.every((a) => a >= 0xdf40), "nothing written to IO1 (the agent's code)");
  return t;
}

test('agent', () => {
  const t = agent();
  assert.deepEqual(t.b.scans, [14, 15, 15], 'VIO_SCAN, then the free numbers 8 and 9');
  assert.equal(t.row(1), 'SD  8: (Nothing mounted)');
  assert.equal(t.row(3), 'List: SD (4 entries)' + pad(8) + 'Alt: 1 tap');
  t.keys(RET);
  assert.equal(t.drive.units.get(8).mounted, '/games/zork.d64');
  t.keys('a');
  assert.ok(t.b.fastOpens > 0, "the browser's block listings through the agent's registers");
  t.b.press(LEFTARROW, 'q');
  assert.equal(t.b.run(), 'menu');
  assert.equal(t.b.mem[0xdf40], 16, "VIO_MENU at the agent's command register");
});

test('agent with a real drive at 8', () => {
  // the units' numbers are provisional (8, 9) until a scan; the program scans first, so its OPENs never reach the 1541 at 8
  const t = agent({ real: [8] });
  assert.deepEqual([...t.drive.units.keys()].sort((a, b) => a - b), [9, 10]);
  assert.equal(t.row(1), 'SD  9: (Nothing mounted)');
  t.keys(RET);
  assert.equal(t.drive.units.get(9).mounted, '/games/zork.d64');
});

test('agent without USB', () => {
  const t = agent({ real: [8, 9], usb: false });
  assert.deepEqual(t.b.scans, [14, 15]);
  assert.equal(t.row(1), 'SD 10: (Nothing mounted)');
});

test('no TDrive handler', () => {
  // another Special IO (or none): no descriptor at $DF38, so not one write to IO1 / IO2 (the TR menu's handler keeps settings there)
  const t = Run.with(new FakeDrive(makeSd()), { mem: { 56854: 8, 56855: 9 }, layout: null });
  assert.equal(t.b.run(), 'end');
  assert.ok(t.b.screen.text().includes('not active'));
  assert.ok(t.b.screen.text().replaceAll('\n', ' ').includes('TDrive Special IO'));
  assert.deepEqual(t.b.ioWrites, []);
});

test('Multi IO without TDrive', () => {
  // Multi IO with SwiftLink and the REU (Mask1 $06): "TR" at $DF38, but no TDrive in the set, even with Cfg1's Agent bit
  for (const desc of [[0x54, 0x52, 0x06, 0, 0, 0], [0x54, 0x52, 0x06, 0, 0x20, 0], [0x54, 0x51, 0x20, 0, 0, 0]]) {
    const t = Run.with(new FakeDrive(makeSd()), { mem: { 56854: 8, 56855: 9 }, layout: null, desc });
    assert.equal(t.b.run(), 'end', JSON.stringify(desc));
    assert.ok(t.b.screen.text().includes('not active'));
    assert.deepEqual(t.b.ioWrites, []);
  }
});

test('too long to save', () => {
  const cfg = '/a.d64, 1, 1\r\n/b.d64, 2, 2\r\n' + range(25).map(() => `# ${'x'.repeat(76)}\r\n`).join('');
  const t = new Run({ cfg });
  t.keys('+');
  assert.equal(t.row(20), 'List too long to save');
  assert.equal(t.config(), cfg.toLowerCase());
  assert.deepEqual(t.entryHead(4), ['1', '/b.d64'], 'changed on the screen, as before');
});

test('a long file keeps its lines', () => {
  const entry = (i) => `/x${pad2(i)}.d64, ${i % 16}, ${i % 21}`;
  const lines = [...range(60).map((i) => `# comment ${i} with a " quote`), ...range(20).map(entry)];
  const t = new Run({ cfg: lines.join('\n') + '\n' });
  assert.equal(t.row(3), 'List: SD (20 entries)' + pad(7) + 'Alt: 1 tap');
  t.keys(DOWN, DOWN, '+', 'd', 'y');
  const want = [...lines.slice(0, 60), ...[0, 1, 3, 4].map(entry), ...lines.slice(65)];
  assert.deepEqual(t.config().split('\n').slice(0, -1), want);
  assert.equal(t.row(20), 'Saved');
});

test('never closes the command channel while working', () => {
  const t = new Run();
  t.keys(RET, 'u', 'a', LEFTARROW, 't', 't');
  assert.equal(t.drive.closedAll, 0);
});
