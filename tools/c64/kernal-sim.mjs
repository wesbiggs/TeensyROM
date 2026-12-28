// SPDX-License-Identifier: MIT
// A C64 program run on the host 6502 with the KERNAL calls it makes answered here, for tdconfig-run.test.mjs and
// tdcopy-run.test.mjs. Ported from
// teensyrom-tdrive's tests/c64_sim.py.
//
// The program is loaded from its PRG and started at its BASIC stub's SYS address, as if BASIC had called it. A JSR to one of the
// jump-table entries in `traps` returns like the real routine: SETLFS, SETNAM, OPEN, CLOSE, CHKIN, CHKOUT, CLRCHN, CHRIN, CHROUT,
// GETIN, PLOT, LISTEN, SECOND, UNLSN. Any other jump into the ROM is an error. Files go to a drive object (open / close / get /
// getline / put / st, and units as a Map; chans as a Map for the fast LOAD), the screen is a 40x25 model with cursor addressing, reverse, colour codes and both
// character sets, and keys come from a script. run() returns 'key' when the program waits for a key it does not have, 'end' when
// it returns to BASIC and 'menu' when it writes VIO_MENU (answered at STAT unless menuAnswer is false). The fast LOAD's block
// commands FLOAD_OPEN / FLOAD_BLK are answered from the drive too (name and blocks in the window at $DF80), unless fast is false
// ("not mine": the program must fall back to OPEN + CHRIN).
//
// layout picks the TDrive handler: 'kernal' (mailbox at $DE0A), 'agent' (mailbox at $DF40; IO1 $DE0A-$DEFF is the agent's code,
// which the program must never write) or null (no TDrive: any write to $DE00-$DFFF fails the run). Which one answers is in Multi
// IO's descriptor at $DF38 ('TR', Mask1 $20 for TDrive, Cfg1 $20 for the agent); desc gives other bytes for it. The device numbers
// are given in mem at the old KERNAL build's $DE16/$DE17 and moved to the layout's registers. Under the agent the bus scan is
// modelled as tdrive/tdrive_vec.c and tdrive/tdrive_io.c do it: real holds the numbers a real drive answers at; the units' numbers
// are provisional until VIO_SCAN / VIO_FREE or, failing that, the engine's own scan at the first OPEN, and an OPEN that reaches a
// real drive is an error unless realOpen is set: then the drive object answers it (a test whose drive plays the real one too).
//
// Kept from the real KERNAL on purpose: CHRIN from a serial file answers CR without reading while ST ($90) is not 0, every read ORs
// its bits into ST, and bytes sent to a file reach the drive at UNLISTEN (CLRCHN / CLOSE), so a command is one PRINT#.
import { Mos6502, FLAG } from '../lib/mos6502.mjs';

const COLOR_OF = { 144: 0, 5: 1, 28: 2, 159: 3, 156: 4, 30: 5, 31: 6, 158: 7, 129: 8, 149: 9, 150: 10, 151: 11, 152: 12, 153: 13, 154: 14, 155: 15 };
const STATUS = 0x90;
const TXTCOL = 0x0286;
const END = 0xff00;                            // the return address handed to the program: reaching it means back in BASIC
const DESC = 0xdf38;
const WIN = 0xdf80;
const VIO_MENU = 16;
const VIO_SCAN = 14;
const VIO_FREE = 15;
const FLOAD_OPEN = 9;
const FLOAD_BLK = 10;
const AGENT_CODE = 0xde;                       // what the agent's page reads
export const FL = 'fast-load';                 // the drive channel the fast commands use

const grid = (v) => Array.from({ length: 25 }, () => Array(40).fill(v));

export class Screen {
  constructor() {
    this.ch = grid(' ');
    this.rev = grid(false);
    this.col = grid(1);
    this.r = 0;
    this.c = 0;
    this.reverse = false;
    this.color = 1;
    this.scrolled = 0;
    this.lower = false;                        // the lower-case character set
  }

  clear() {
    for (let r = 0; r < 25; r++) {
      for (let c = 0; c < 40; c++) {
        this.ch[r][c] = ' ';
        this.rev[r][c] = false;
        this.col[r][c] = this.color;
      }
    }
    this.r = this.c = 0;
  }

  put(code) {
    if (code === 147) return this.clear();
    if (code === 14 || code === 142) { this.lower = code === 14; return; }
    if (code === 19) { this.r = this.c = 0; return; }
    if (code === 18) { this.reverse = true; return; }
    if (code === 146) { this.reverse = false; return; }
    if (code in COLOR_OF) { this.color = COLOR_OF[code]; return; }
    if (code === 17) { this.r = Math.min(24, this.r + 1); return; }
    if (code === 145) { this.r = Math.max(0, this.r - 1); return; }
    if (code === 13) { this.c = 0; this.newline(); this.reverse = false; return; }
    if ((code & 0x7f) < 32) return;
    this.ch[this.r][this.c] = this.glyph(code);
    this.rev[this.r][this.c] = this.reverse;
    this.col[this.r][this.c] = this.color;
    if (++this.c >= 40) { this.c = 0; this.newline(); }   // the C64 wraps as soon as the last column is written
  }

  // what the set displays: in the lower-case set $41-$5A are small letters and $C1-$DA capitals
  glyph(code) {
    if ((code >= 0xc1 && code <= 0xda) || (code >= 0x61 && code <= 0x7a)) return this.lower ? String.fromCharCode((code & 0x1f) + 64) : '?';
    if (code >= 0x41 && code <= 0x5a && this.lower) return String.fromCharCode(code + 32);
    return String.fromCharCode(code);
  }

  newline() {
    if (this.r < 24) { this.r++; return; }
    this.scrolled++;
    for (const g of [this.ch, this.rev, this.col]) g.shift();
    this.ch.push(Array(40).fill(' '));
    this.rev.push(Array(40).fill(false));
    this.col.push(Array(40).fill(1));
  }

  row(r) { return this.ch[r].join('').trimEnd(); }
  text() { return Array.from({ length: 25 }, (_, r) => this.row(r)).join('\n'); }
}

// ASCII text to the keys that type it: unshifted letters give the upper-case codes
export const petscii = (s) => [...s].map((c) => (c >= 'a' && c <= 'z' ? c.charCodeAt(0) - 32 : c.charCodeAt(0)));
const latin1 = (bytes) => Buffer.from(bytes).toString('latin1');

export class C64 {
  constructor(prg, drive, { mem = {}, menuAnswer = true, fast = true, layout = 'kernal', real = [], realOpen = false, desc } = {}) {
    prg = Uint8Array.from(prg);
    this.mem = new Uint8Array(0x10000);
    const load = prg[0] | (prg[1] << 8);
    this.mem.set(prg.subarray(2), load);
    this.layout = layout;
    this.real = new Set(real);
    this.realOpen = realOpen;
    const base = layout === 'agent' ? 0xdf40 : 0xde0a;
    [this.CMD, this.ARG, this.DATA, this.STAT, this.ST, this.LEN] = [0, 1, 2, 3, 4, 5].map((i) => base + i);
    this.DEV0 = base + 6;
    if (layout === 'agent') this.mem.fill(AGENT_CODE, 0xde0a, 0xdf00);
    if (desc === undefined && layout !== null) desc = [0x54, 0x52, 0x20, 0, layout === 'agent' ? 0x20 : 0, 0];
    if (desc) this.mem.set(desc, DESC);
    for (const [k, v] of Object.entries(mem)) {
      const a = Number(k);
      this.mem[a >= 0xde10 && a <= 0xde1a ? this.DEV0 + a - 0xde16 : a] = v;
    }
    this.scanPending = layout === 'agent';    // the agent's units have provisional numbers until a scan
    this.released = null;
    this.scans = [];
    this.ioWrites = [];
    this.screen = new Screen();
    this.drive = drive;
    this.keys = [];
    this.files = new Map();
    this.inp = null;
    this.outp = null;
    this.wbuf = [];
    this.cmdbuf = new Map();
    this.lfs = [0, 0, 0];
    this.name = '';
    this.ldev = null;
    this.steps = 0;
    this.menu = false;
    this.menuAnswer = menuAnswer;
    this.fast = fast;
    this.fastBlocks = 0;
    this.fastOpens = 0;
    this.cpu = new Mos6502({ read: (a) => this.mem[a], write: (a, v) => this.write(a, v) });
    this.cpu.s = 0xf6;
    this.push((END - 1) >> 8);
    this.push((END - 1) & 0xff);
    const sys = prg.indexOf(0x9e) + 1;
    this.cpu.pc = Number(latin1(prg.subarray(sys, prg.indexOf(0, sys))).trim());
    this.traps = {
      0xffba: () => this.setlfs(), 0xffbd: () => this.setnam(), 0xffc0: () => this.open(), 0xffc3: () => this.close(),
      0xffc6: () => this.chkin(), 0xffc9: () => this.chkout(), 0xffcc: () => this.clrchn(), 0xffcf: () => this.chrin(),
      0xffd2: () => this.chrout(), 0xffe4: () => this.getin(), 0xfff0: () => this.plot(),
      0xffb1: () => this.listen(), 0xff93: () => this.second(), 0xffae: () => {},
    };
  }

  // ---- CPU helpers ----
  push(v) { this.mem[0x100 + this.cpu.s] = v; this.cpu.s = (this.cpu.s - 1) & 0xff; }
  pull() { this.cpu.s = (this.cpu.s + 1) & 0xff; return this.mem[0x100 + this.cpu.s]; }

  ret({ a, x, y, carry } = {}) {
    const c = this.cpu;
    if (a !== undefined) c.a = a & 0xff;
    if (x !== undefined) c.x = x & 0xff;
    if (y !== undefined) c.y = y & 0xff;
    if (carry !== undefined) c.p = carry ? c.p | FLAG.C : c.p & ~FLAG.C;
    c.p = (c.p & ~(FLAG.Z | FLAG.N)) | (c.a === 0 ? FLAG.Z : 0) | (c.a & 0x80);
  }

  run(maxSteps = 20_000_000) {
    const c = this.cpu;
    for (;;) {
      const pc = c.pc;
      if (pc === END) return 'end';
      const t = this.traps[pc];
      if (t) {
        if (t() === 'wait') return 'key';
        const lo = this.pull();
        const hi = this.pull();
        c.pc = ((hi << 8) | lo) + 1;
        continue;
      }
      if (pc >= 0xa000 && !(pc >= 0xc000 && pc < 0xd000)) throw new Error(`call into the ROM at $${pc.toString(16)}, not modelled`);
      c.step();
      if (this.menu) return 'menu';
      if (++this.steps > maxSteps) throw new Error(`runaway program at $${c.pc.toString(16)}`);
    }
  }

  press(...keys) {
    for (const k of keys) {
      if (typeof k === 'string') this.keys.push(...petscii(k));
      else this.keys.push(k);
    }
  }

  // the program's stores; the model's own answers go straight to mem
  write(a, v) {
    if (a >= 0xde00 && a < 0xe000) {
      const ok = this.layout !== null && ((a >= this.CMD && a <= this.LEN) || (a >= WIN && a < WIN + 128));
      if (!ok) throw new Error(`write of $${v.toString(16)} to $${a.toString(16)}: not a register of this TDrive handler (${this.layout})`);
      this.ioWrites.push(a);
      if (a === this.CMD) this.mbxCmd(v);
    }
    this.mem[a] = v;
  }

  // ---- the agent's bus scan (tdrive_scan_begin / tdrive_scan_free) ----
  publish() {
    const n = Object.fromEntries([...this.drive.units].map(([d, u]) => [u.title, d]));
    this.mem[this.DEV0] = n.SD ?? 0;
    this.mem[this.DEV0 + 1] = n.USB ?? 0;
  }

  scanBegin() {
    this.scanPending = false;
    this.released = [...this.drive.units.values()].sort((p, q) => (p.title !== 'SD') - (q.title !== 'SD'));
    this.drive.units = new Map();
    this.publish();
    return this.released.length;
  }

  scanFree(dev) {
    if (this.released?.length && dev >= 8 && dev <= 30 && !this.drive.units.has(dev)) this.drive.units.set(dev, this.released.shift());
    this.publish();
    return this.released.length;
  }

  mbxCmd(v) {
    const m = this.mem;
    if (v === VIO_SCAN || v === VIO_FREE) {
      if (this.layout !== 'agent') throw new Error(`bus scan command under the ${this.layout} layout`);
      this.scans.push(v);
      m[this.DATA] = v === VIO_SCAN ? this.scanBegin() : this.scanFree(m[this.ARG]);
      m[this.ST] = 0;
      m[this.STAT] = 0x5a;
      return;
    }
    if (v === FLOAD_OPEN || v === FLOAD_BLK) {
      if (this.scanPending) { m[this.STAT] = 0x3c; return; }   // SCANREQ: a transaction before any scan
      if (!this.fast) { m[this.STAT] = 0xa5; return; }
      m[this.ST] = 0;
      const d = this.drive;
      if (v === FLOAD_OPEN) {                  // as fload_open in tdrive/tdrive_io.c: OPEN on secondary 0, the first two bytes
        this.fastOpens++;
        d.close(FL);
        const name = latin1(m.subarray(WIN, WIN + m[this.LEN]));
        const dev = m[this.ARG];
        if (!d.units.has(dev)) m[this.DATA] = 5;
        else {
          d.open(FL, dev, 0, name);
          if (d.chans.get(FL).kind !== 'r') { d.close(FL); m[this.DATA] = 4; }
          else {
            for (let i = 0; i < 2; i++) m[WIN + i] = d.get(FL);
            m[this.DATA] = 0;
          }
        }
      } else {                                 // fload_blk: up to 128 bytes, ST $40 with the last block, then the channel closes
        let n = 0;
        let st = 0x40;
        if (d.chans.has(FL)) {
          st = 0;
          while (n < 128) {
            m[WIN + n++] = d.get(FL);
            if (d.st & 0x40) { st = 0x40; break; }
          }
          if (st) d.close(FL);
          this.fastBlocks++;
        }
        m[this.DATA] = n;
        m[this.ST] = st;
      }
      m[this.STAT] = 0x5a;
      return;
    }
    if (v !== VIO_MENU) throw new Error(`mailbox command ${v}, not modelled`);
    m[this.STAT] = this.menuAnswer ? 0x5a : 0x80;
    this.menu = this.menuAnswer;
  }

  // ---- KERNAL ----
  setlfs() { this.lfs = [this.cpu.a, this.cpu.x, this.cpu.y]; }

  setnam() {
    const a = this.cpu.x | (this.cpu.y << 8);
    this.name = latin1(this.mem.subarray(a, a + this.cpu.a));
  }

  open() {
    const [lf, dev, sa] = this.lfs;
    if (this.files.has(lf)) return this.ret({ a: 2, carry: 1 });
    if (this.scanPending && dev >= 4 && this.name) {   // the agent's engine scans at the run's first OPEN
      this.scanBegin();
      for (let d = 8; d < 31 && this.released.length; d++) if (!this.real.has(d)) this.scanFree(d);
    }
    if (this.real.has(dev) && !this.drive.units.has(dev) && !this.realOpen) throw new Error(`OPEN ${lf},${dev},${sa},${this.name} reached a real drive`);
    if (!this.drive.units.has(dev) && !(this.realOpen && this.real.has(dev))) {
      this.mem[STATUS] |= 0x80;
      return this.ret({ a: 5, carry: 1 });
    }
    this.files.set(lf, [dev, sa]);
    this.drive.open(lf, dev, sa, this.name);
    return this.ret({ carry: 0 });
  }

  flush() {
    if (this.outp !== null && this.wbuf.length) this.drive.put(this.outp, latin1(this.wbuf));
    this.wbuf = [];
  }

  close() {
    const lf = this.cpu.a;
    if (lf === this.outp) { this.flush(); this.outp = null; }
    if (lf === this.inp) this.inp = null;
    if (this.files.delete(lf)) this.drive.close(lf);
    this.cmdbuf.delete(lf);
    this.ret({ carry: 0 });
  }

  chkin() {
    const lf = this.cpu.x;
    if (!this.files.has(lf)) return this.ret({ a: 3, carry: 1 });
    this.inp = lf;
    return this.ret({ carry: 0 });
  }

  chkout() {
    const lf = this.cpu.x;
    if (!this.files.has(lf)) return this.ret({ a: 3, carry: 1 });
    this.flush();
    this.outp = lf;
    return this.ret({ carry: 0 });
  }

  clrchn() {
    this.flush();
    this.inp = this.outp = null;
  }

  chrin() {
    if (this.inp === null) throw new Error('CHRIN from the keyboard is not modelled');
    if (this.mem[STATUS]) return this.ret({ a: 13 });
    const [, sa] = this.files.get(this.inp);
    let b;
    let st;
    if (sa === 15) {
      let buf = this.cmdbuf.get(this.inp);
      if (!buf?.length) buf = [...Buffer.from(this.drive.getline(this.inp) + '\r', 'latin1')];
      b = buf.shift();
      st = buf.length ? 0 : 64;
      this.cmdbuf.set(this.inp, buf);
    } else {
      b = this.drive.get(this.inp);
      st = this.drive.st;
    }
    this.mem[STATUS] |= st;
    return this.ret({ a: b, carry: 0 });
  }

  chrout() {
    if (this.outp === null) {                  // the text colour is $0286, as in the KERNAL: a colour code sets it, a program may too
      this.screen.color = this.mem[TXTCOL] & 15;
      this.screen.put(this.cpu.a);
      this.mem[TXTCOL] = this.screen.color;
    } else this.wbuf.push(this.cpu.a);
    this.ret({ carry: 0 });
  }

  getin() {
    if (!this.keys.length) return 'wait';
    return this.ret({ a: this.keys.shift(), carry: 0 });
  }

  plot() {
    if (this.cpu.p & FLAG.C) return this.ret({ x: this.screen.r, y: this.screen.c });
    this.screen.r = Math.min(24, this.cpu.x);
    this.screen.c = Math.min(39, this.cpu.y);
    return undefined;
  }

  listen() { this.ldev = this.cpu.a; }

  second() {
    if (!this.drive.units.has(this.ldev) && !this.real.has(this.ldev)) this.mem[STATUS] |= 0x80;
  }
}
