// SPDX-License-Identifier: MIT
// Runs Browse (Source/C64/TeensyTLS/browse.a) whole, from its URL line through
// the page and its links, against a model of the TeensyTLS host's SwiftLink
// modem, and checks what it dials and what reaches CHROUT.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { FLAG, Mos6502 } from '../lib/mos6502.mjs';
import { commandExists } from '../lib/toolchain.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');

const CHROUT = 0xffd2;
const GETIN = 0xffe4;
const PLOT = 0xfff0;
const KEYPORT = 0xff00;    // GETIN's stub reads the next key here
const JIFFY = 0xa0;        // the jiffy clock, high byte first
const ST_DCD = 0x40;       // high while no carrier
const ST_TXEMPTY = 0x10;
const ST_RXFULL = 0x08;
const MORE = 'SPC more B prev Q links / URL ? help';
const BACK = 'SPC next  B prev  ? help';
const LIST = 'CRSR choose  RETURN go  / URL  ? help';
const END = 'R reload ← back B prev / URL ? help';
const HOME = 'atdt file+tr:///TeensyTLS/html/index.html';
const SFDX = 0xcb;         // the key held, $40 for none
const STKEY = 0x91;        // the IRQ's scan of RUN/STOP's row, $7F with it down
const PERIOD = 11;         // instructions between bytes at 230400
const JIFFY_STEPS = 5500;  // instructions in a sixtieth of a second, at about three cycles each
const SECOND = 60 * JIFFY_STEPS;

function assemble() {
  const out = fs.mkdtempSync(path.join(os.tmpdir(), 'browse-test-'));
  try {
    const prg = path.join(out, 'browse.prg');
    const labels = path.join(out, 'labels');
    const r = spawnSync('acme', ['-f', 'cbm', '-o', prg, '--vicelabels', labels,
      path.join(root, 'Source/C64/TeensyTLS/browse.a')], { encoding: 'utf8' });
    assert.equal(r.status, 0, r.stderr);
    const L = Object.fromEntries([...fs.readFileSync(labels, 'utf8').matchAll(/^al C:([0-9a-f]+) \.(\w+)$/gim)]
      .map((m) => [m[2], parseInt(m[1], 16)]));
    return { bytes: fs.readFileSync(prg), L };
  } finally {
    fs.rmSync(out, { recursive: true, force: true });
  }
}

// ASCII as the C64 keys that type it.
const keysFor = (s) => [...s].map((c) => {
  const b = c.charCodeAt(0);
  if (b >= 0x61 && b <= 0x7a) return b - 0x20;
  if (b >= 0x41 && b <= 0x5a) return b + 0x80;
  return b;
});

// ModemText.h's CaseKept: what the modem makes of each key.
const caseKept = (k) => {
  if (k >= 0x41 && k <= 0x5a) return String.fromCharCode(k + 0x20);
  if (k >= 0xc1 && k <= 0xda) return String.fromCharCode(k - 0x80);
  if (k === 0x5f) return '_';
  k &= 0x7f;
  if (k & 0x40) k |= 0x20;
  return String.fromCharCode(k);
};

// PETSCII in the lower-case set as text: a clear screen is a form feed, colors
// and other controls vanish.
function render(bytes) {
  let s = '';
  for (const b of bytes) {
    if (b === 0x93) s += '\f';
    else if (b === 0x0d) s += '\n';
    else if (b === 0x14) s = s.slice(0, -1);
    else if (b >= 0x41 && b <= 0x5a) s += String.fromCharCode(b + 0x20);
    else if (b >= 0xc1 && b <= 0xda) s += String.fromCharCode(b - 0x80);
    else if (b >= 0x61 && b <= 0x7a) s += String.fromCharCode(b - 0x20);
    else if (b === 0xa4) s += '_';
    else if (b === 0x5f) s += '←';
    else if (b >= 0x20 && b < 0x41) s += String.fromCharCode(b);
    else if (b === 0x5b || b === 0x5d) s += String.fromCharCode(b);
  }
  return s;
}

class Session {
  // `answer(line)` gives, for each line the program dials, the modem's reply
  // as [text, carrier] pieces, after `dial` steps. Any other line is answered ERROR.
  // `cls` has the CHROUT stub clear screen memory on a clear screen; RUN/STOP
  // goes down at step `stopAt`, if given, and stays down.
  // `home`, if given, is the home page's body; without it the start's dial of
  // the home page fails, as with no card, and is not counted in `dialed`.
  constructor({ bytes, L }, { keys = [], answer, dial = 2 * SECOND, hold = 0, cls = false, stopAt = 0, home = null }) {
    this.home = home;
    this.homeDials = 0;
    this.L = L;
    this.cls = cls;
    this.stopAt = stopAt;
    this.ram = new Uint8Array(0x10000);
    this.ram.set(bytes.subarray(2), bytes[0] | (bytes[1] << 8));
    this.ram[CHROUT] = 0x60;
    this.ram.set([0xad, KEYPORT & 0xff, KEYPORT >> 8, 0x60], GETIN);   // lda KEYPORT; rts
    this.ram[PLOT] = 0x60;
    this.ram[SFDX] = 0x40;
    this.hold = hold;
    this.releaseAt = 0;
    this.keyReads = [];    // the step each key was taken at
    this.keys = [...keys];
    this.answer = answer;
    this.dial = dial;
    this.heldUntil = 0;
    this.tickDue = false;
    this.status = ST_TXEMPTY | ST_DCD;
    this.data = 0;
    this.line = [];
    this.dialed = [];
    this.rx = [];          // [byte, carrier], sent up to rxAt
    this.rxAt = 0;
    this.printed = [];
    this.steps = 0;
    this.connected = false;
    this.lastTx = -SECOND;
    this.plus = 0;
    this.aborted = 0;      // times +++ hung up
    this.bodyRead = 0;     // page bytes the C64 took
    this.waits = [];       // for each byte read, the instructions it waited in the data register
    this.cpu = new Mos6502({
      read: (a) => {
        if (a === KEYPORT) {
          if (!this.keys.length) return 0;
          this.keyReads.push(this.steps);
          if (this.hold) { this.ram[SFDX] = 0x3c; this.releaseAt = this.steps + this.hold; }
          return this.keys.shift();
        }
        if (a === L.sw_data) {
          if (this.status & ST_RXFULL) this.waits.push(this.steps - this.sentAt);
          this.status &= ~ST_RXFULL;
          return this.data;
        }
        if (a === L.sw_stat) return this.status;
        return this.ram[a];
      },
      write: (a, v) => {
        if (a === L.sw_data) this.typed(v);
        else if (a >= 0xd000 && a < 0xe000) { /* VIC and the rest */ }
        else this.ram[a] = v;
      },
    });
    this.cpu.pc = L.start;
    this.cpu.s = 0xff;
    this.cpu.p &= ~FLAG.I;   // as RUN leaves it
  }

  // The KERNAL's IRQ: the jiffy clock goes up between instructions, never
  // while interrupts are masked.
  tick() {
    if (this.cpu.p & FLAG.I) { this.tickDue = true; return; }
    this.tickDue = false;
    for (let i = JIFFY + 2; i >= JIFFY && ++this.ram[i] === 0x100; i--) this.ram[i] = 0;
  }

  get pending() { return this.rxAt < this.rx.length; }

  queue(pieces) {
    for (const [text, carrier] of pieces) for (const b of Buffer.from(text, 'utf8')) this.rx.push([b, carrier]);
  }

  // IOH_Swiftlink.c's poll: while connected, keys go to the host, and +++ counts
  // only after a second with none; otherwise they build the command line.
  typed(k) {
    const quiet = this.steps - this.lastTx > SECOND;
    this.lastTx = this.steps;
    if (this.connected) {
      this.plus = k === 0x2b && (quiet || this.plus) ? (this.plus + 1) % 4 : 0;
      this.plusAt = this.steps;
    } else if (k === 0x0d) {
      const line = this.line.map(caseKept).join('');
      this.line = [];
      if (line === HOME && this.home === null) {
        this.homeDials++;
        this.queue([[pet('\rReading the card...\r*not on the card ($1A/0)*\r'), false], ['NO ANSWER\r', false]]);
      } else if (line.startsWith('atdt')) {
        const reply = line === HOME ? fetched(this.home) : this.answer(line);
        // AT_HostDial returns only once the page's headers are in, and the
        // poll stamps LastTxMillis after it: the guard runs from there
        this.dialed.push(line);
        this.queue(reply);
        this.heldUntil = this.lastTx = this.steps + this.dial;
      } else this.queue([['\r', false], ['ERROR\r', false]]);
    } else this.line.push(k);
  }

  // A second after +++: what the modem has queued still goes out, then the
  // hang-up's message, and NO CARRIER if the page was still coming.
  hangUp() {
    this.plus = 0;
    this.aborted++;
    if (this.connected) {
      const queued = [];
      while (this.pending && this.rx[this.rxAt][1] && queued.length < 2000) queued.push(this.rx[this.rxAt++]);
      this.rx = queued;
      this.rxAt = 0;
      this.connected = false;
      this.queue([[pet('*aborted by user*\r'), false], ['NO CARRIER\r', false]]);
    } else {
      this.lateHangUp = true;
      this.queue([[pet('*aborted by user*\r'), false]]);
    }
  }

  // Runs until the program waits for a key at one of `at` (by default the
  // link list or the end of a page with none, with nothing left to send it)
  // for the `menus`th time; keys not yet taken are left. The pager stops
  // with the page still coming.
  run(menus = 1, at = ['lvkeys', 'emkeys'], limit = 40_000_000) {
    const stops = at.map((name) => this.L[name]);
    const drained = !at.includes('mkeys');
    let wait = 0;
    let seen = 0;
    let atMenu = false;
    for (; this.steps < limit; this.steps++) {
      if (this.steps % JIFFY_STEPS === 0 || this.tickDue) this.tick();
      if (this.plus === 3 && this.steps - this.lastTx > SECOND) this.hangUp();
      const pc = this.cpu.pc;
      if (pc === CHROUT) {
        this.printed.push(this.cpu.a);
        if (this.cls && this.cpu.a === 0x93) this.ram.fill(0x20, 0x0400, 0x07e8);
      }
      if (this.releaseAt && this.steps >= this.releaseAt) { this.ram[SFDX] = 0x40; this.releaseAt = 0; }
      if (this.stopAt && this.steps >= this.stopAt) this.ram[STKEY] = 0x7f;
      if (stops.includes(pc) && !atMenu) {
        atMenu = true;
        if (++seen === menus && (!drained || !this.pending)) return;
      } else if (pc === this.L.dial || pc === this.L.more) atMenu = false;
      this.cpu.step();
      if (wait) wait--;
      if (this.pending && !wait && !(this.status & ST_RXFULL) && this.steps >= this.heldUntil) {
        const [b, carrier] = this.rx[this.rxAt++];
        this.data = b;
        this.status = (this.status & ~ST_DCD) | ST_RXFULL | (carrier ? 0 : ST_DCD);
        if (carrier) this.bodyRead++;
        this.sentAt = this.steps;
        this.connected = carrier;
        wait = PERIOD;
      }
    }
    throw new Error(`no menu after ${limit} steps; screen so far:\n${this.screen}`);
  }

  // The links kept, as URLs.
  get links() {
    const { L, ram } = this;
    return Array.from({ length: ram[L.linkcount] }, (_, i) => {
      let at = ram[L.urlplo + i] | (ram[L.urlphi + i] << 8);
      let url = '';
      while (ram[at]) url += String.fromCharCode(ram[at++]);
      return url;
    });
  }

  // The link regions on the screen now, and which one is chosen.
  get regions() {
    const { L, ram } = this;
    return Array.from({ length: ram[L.regcount] }, (_, i) => ({
      row: ram[L.regrow + i], col: ram[L.regcol + i], len: ram[L.reglen + i], link: ram[L.reglink + i],
    }));
  }

  get chosen() { return this.ram[this.L.sel]; }

  // Whether the screen shows `region` in reverse: its cells' bit 7, which only
  // the chooser sets here (CHROUT is a stub).
  reversed({ row, col, len }) {
    return Array.from({ length: len }, (_, i) => this.ram[0x0400 + row * 40 + col + i] & 0x80).every(Boolean);
  }

  get screen() { return render(this.printed); }

  // What the last page showed: everything after its last clear screen.
  get lastScreen() { const s = this.screen; return s.slice(s.lastIndexOf('\f') + 1); }

  // The last page whole, from CONNECT, its screens joined and the pager's prompts gone.
  get page() {
    const s = this.screen;
    return s.slice(s.lastIndexOf('connect\n') + 8).replaceAll(`${MORE}\f`, '');
  }
}

// The modem's own messages as HostToPETSCII sends them, the case of each
// letter swapped; its result codes (CONNECT, NO ANSWER) go out as ASCII capitals.
const pet = (s) => s.replace(/[a-z]/gi, (c) => (c < 'a' ? c.toLowerCase() : c.toUpperCase()));

// A page fetched as the host's modem sends it.
const fetched = (body) => [[pet('\rTrying host...\r'), false], ['CONNECT\r', false], [body, true], ['NO CARRIER\r', false]];

const skip = !commandExists('acme') && !inCi && 'acme is not on PATH';

const PAGE = `<!DOCTYPE html>
<HTML><Head><meta charset="utf-8"><TITLE>A &amp; B</TITLE>
<style>p { color: red; }</style><script>if (a<b) document.write("<p>no</p>");</script>
</head>
<body><!-- a comment > with a bracket -->
<h1>Heading</h1>
<p>One   two
three &lt;tag&gt; caf&#233; &#x41;&#66; ’quoted”&nbsp;x</p>
<p>Line<br>break<br/>again</p>
<a href="https://other.example/x?a=1&amp;b=2">Absolute link</a>
<a href="/root">Root</a> <a href='rel.html'>Relative</a> <a href=?q=1>Query</a>
<a href="#top">Fragment</a> <a href="mailto:me@example.com">Mail</a>
<a href="//cdn.example/y">Scheme-relative</a> <a href="next.html"><img src=x></a>
</body></html>`;

const SPACE = 0x20, K_DOWN = 0x11, K_UP = 0x91, K_RETURN = 0x0d, K_R = 0x52, K_BACK = 0x5f;
const paras = (n) => Array.from({ length: n }, (_, i) => `<p>para ${i}</p>`).join('');
const links = (n) => Array.from({ length: n }, (_, i) => `<a href="/l${i}">L${i}</a>`).join('');
const linked = (n, at = '/l') => Array.from({ length: n }, (_, i) => `<a href="${at}${i}">L${i}</a>`).join(' ');
const list = (n, from = 0) => Array.from({ length: n }, (_, i) => `${from + i} L${from + i}`).join('\n');

test('a page shows its title and text, then its links listed and resolved against its URL', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('example.com/Dir/page.html\r'), SPACE],
    answer: () => fetched(PAGE),
  });
  s.run();
  assert.deepEqual(s.dialed, ['atdt https+tr://example.com/Dir/page.html']);
  const screen = s.page;
  assert.match(screen, /^\fA & B\n\nHeading\n\nOne two three <tag> caf\? AB 'quoted" x\n\nLine\nbreak\nagain\n\n/);
  assert.doesNotMatch(screen, /color|document|no\n|comment/);
  assert.match(screen, /\n\nAbsolute link Root Relative Query\nFragment Mail Scheme-relative\n\f0 Absolute/);
  assert.equal(s.lastScreen, ['0 Absolute link', '1 Root', '2 Relative', '3 Query', '4 Scheme-relative', '5 -', LIST].join('\n'));
  assert.deepEqual(s.links, [
    'https://other.example/x?a=1&b=2',
    'https://example.com/root',
    'https://example.com/Dir/rel.html',
    'https://example.com/Dir/page.html?q=1',
    'https://cdn.example/y',
    'https://example.com/Dir/next.html',
  ]);
});

test('a link is followed by its number, and / types a new URL', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('a.example/\r'), SPACE, 0x31, 0x2f, ...Array(8).fill(0x14), ...keysFor('http://b.example/Q\r')],
    answer: (line) => fetched(line.endsWith('a.example/') ? '<a href="x">X</a><a href="/Y">Y</a>' : 'Page'),
  });
  s.run(3);
  assert.deepEqual(s.dialed, ['atdt https+tr://a.example/', 'atdt https+tr://a.example/Y', 'atdt http+tr://b.example/Q']);
});

test('a failed fetch keeps the modem\'s reason on the screen', { skip }, () => {
  const s = new Session(assemble(), {
    keys: keysFor('bad.example\r'),
    answer: () => [[pet('\rTrying bad.example...\r*certificate not trusted ($0C/8)*\r'), false], ['NO ANSWER\r', false]],
  });
  s.run();
  assert.ok(s.screen.endsWith(`certificate not trusted ($0C/8)*\nno answer\n${END}`), s.lastScreen);
});

test('text wraps at word breaks within 39 columns, and the pager holds the page a screen at a time', { skip }, () => {
  const words = Array.from({ length: 600 }, (_, i) => `word${i}`);
  const s = new Session(assemble(), {
    keys: [...keysFor('long.example\r'), ...Array(20).fill(SPACE)],
    answer: () => fetched(`<p>${words.join(' ')}</p><a href="z">end</a>`),
  });
  s.run();
  const screens = s.screen.split('\f').slice(4).filter(Boolean);   // after the home page's dial, the title screen and the dial
  assert.ok(screens.length > 4, `${screens.length} screens`);
  const pages = screens.slice(0, -1);              // then the list
  for (const screen of pages.slice(0, -1)) assert.equal(screen.split('\n').length - 1, 24);
  const lines = pages.join('\n').replaceAll(MORE, '').split('\n');
  for (const line of lines) assert.ok(line.length <= 39, `"${line}" is ${line.length} wide`);
  assert.deepEqual(lines.filter((l) => l.startsWith('word')).join(' ').split(' '), words);
  assert.equal(s.lastScreen, `0 end\n${LIST}`);
  assert.deepEqual(s.links, ['https://long.example/z']);
});

test('Q at the pager stops showing the page and goes to its links', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('q.example\r'), 0x51, 0x31],
    answer: (line) => fetched(line.endsWith('q.example') ? paras(80) + links(12) + paras(300) : '<p>next</p>'),
  });
  s.run(2);
  assert.equal(s.aborted, 0);
  const screen = s.screen;
  assert.doesNotMatch(screen, /para 79/);
  assert.match(screen, new RegExp(`\f${list(12)}\n${LIST.replace("?", "\\?")}`));
  assert.deepEqual(s.dialed, ['atdt https+tr://q.example', 'atdt https+tr://q.example/l1']);
  assert.match(s.page, /^\fnext\n/);
});

test('Q hangs up once the list is full, at 200 links', { skip }, () => {
  const rest = paras(20000);
  const s = new Session(assemble(), {
    keys: [...keysFor('q.example\r'), 0x51, 0x31],
    answer: (line) => fetched(line.endsWith('q.example') ? links(250) + rest : '<p>next</p>'),
  });
  s.run(2);
  assert.equal(s.aborted, 1);
  assert.ok(s.bodyRead < rest.length / 4, `${s.bodyRead} of ${rest.length} page bytes read`);
  // the hang-up's own lines are read before the next dial, which then works
  assert.deepEqual(s.dialed, ['atdt https+tr://q.example', 'atdt https+tr://q.example/l1']);
  assert.match(s.page, /^\fnext\n/);
});

test('a hang-up answered after the page ended on its own is read before the next dial', { skip }, () => {
  // +++ goes while the page is still coming, the page ends inside the modem's
  // second, and its "*aborted by user*" comes after NO CARRIER.
  const s = new Session(assemble(), {
    keys: [...keysFor('q.example\r'), 0x51, 0x31],
    answer: (line) => fetched(line.endsWith('q.example') ? links(200) + paras(1200) : '<p>next</p>'),
  });
  s.run(2);
  assert.equal(s.lateHangUp, true);
  assert.deepEqual(s.dialed, ['atdt https+tr://q.example', 'atdt https+tr://q.example/l1']);
  assert.match(s.page, /^\fnext\n/);
});

test('a link too long to dial is shown as text but not listed', { skip }, () => {
  const long = `/${'x'.repeat(130)}`;
  const s = new Session(assemble(), {
    keys: [...keysFor('t.example\r'), SPACE],
    answer: () => fetched(`<a href="${long}">Long</a> <a href="/ok">Ok</a>`),
  });
  s.run();
  assert.equal(s.lastScreen, `0 Ok\n${LIST}`);
  assert.deepEqual(s.links, ['https://t.example/ok']);
});

test('punctuation reaches the page, and the left-arrow key types "_" in a URL', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('u.example/a_b\r')],
    answer: () => fetched('<p>Hi! a&#32;b</p>'),
  });
  s.run();
  assert.deepEqual(s.dialed, ['atdt https+tr://u.example/a_b']);
  assert.match(s.page, /^\fHi! a b\n/);
});

test('a last page byte read as carrier drops does not hide NO CARRIER', { skip }, () => {
  // ModemClient::connected() raises DCD once its queue is empty, which can be
  // while the page's last byte still waits in the data register.
  const s = new Session(assemble(), {
    keys: [...keysFor('e.example\r'), SPACE, 0x30],
    answer: (line) => (line.endsWith('e.example')
      ? [['CONNECT\r', false], ['<a href="/n">N</a></html', true], ['>NO CARRIER\r', false]]
      : fetched('<p>next</p>')),
  });
  s.run(2);
  assert.deepEqual(s.dialed, ['atdt https+tr://e.example', 'atdt https+tr://e.example/n']);
  assert.match(s.page, /^\fnext\n/);
});
test('the jiffy clock is read whole, whichever instruction its IRQ lands after', { skip }, () => {
  const program = assemble();
  // Runs `routine` from a JSR, with one jiffy's IRQ after its `at`th instruction.
  const call = (s, routine, at) => {
    const ret = 0xfff0;
    s.ram[0x1ff] = (ret - 1) >> 8;
    s.ram[0x1fe] = (ret - 1) & 0xff;
    s.cpu.s = 0xfd;
    s.cpu.pc = routine;
    for (let n = 0; s.cpu.pc !== ret; n++) {
      if (n === at || s.tickDue) s.tick();
      s.cpu.step();
    }
    return s.cpu.a;
  };
  for (let at = 0; at < 12; at++) {
    const s = new Session(program, { answer: () => [] });
    const { L, ram } = s;
    ram.set([0, 0x12, 0xff], JIFFY);
    call(s, L.marktime, at);
    const since = ram[L.since] | (ram[L.since + 1] << 8);
    assert.ok(since === 0x12ff || since === 0x1300, `marktime took $${since.toString(16)} with the IRQ after ${at}`);
    ram[L.since] = 0xff;
    ram[L.since + 1] = 0x12;
    ram.set([0, 0x12, 0xff], JIFFY);
    assert.ok(call(s, L.elapsed, at) <= 1, `elapsed with the IRQ after instruction ${at}`);
  }
});

test('a page still coming when Browse is run again is read out before the first dial', { skip }, () => {
  // RUN/STOP-RESTORE mid-page leaves the modem connected: the RETURN that
  // clears its command line goes to the host instead, and NO CARRIER comes
  // in place of ERROR.
  const s = new Session(assemble(), {
    keys: keysFor('n.example\r'),
    answer: () => fetched('<p>new</p>'),
  });
  s.connected = true;
  s.queue([[paras(200), true], ['NO CARRIER\r', false]]);
  s.run();
  assert.deepEqual(s.dialed, ['atdt https+tr://n.example']);
  assert.match(s.page, /^\fnew\n/);
});

test('a head full of style and script is read as fast as the modem sends it', { skip }, () => {
  const css = 'p{color:red}a>b{x:y}\n'.repeat(2000);
  const js = 'if(a<b&&c>d){e("<p>no</p>")}\n'.repeat(1000);
  const head = `<html><head><title>T</title><style>${css}</style><script>${js}</script></head>`;
  const body = `${head}<body><p>News</p><a href="/s">Story</a></body></html>`;
  const s = new Session(assemble(), { keys: [...keysFor('c.example\r'), SPACE], answer: () => fetched(body) });
  s.run();
  assert.match(s.page, /^\fT\n\nNews\n\nStory\n\f0 Story\n/);
  // the style past its first byte, which waits on the parser's ">": each read
  // within the 11 instructions (34 cycles) the modem leaves between bytes. The
  // script's bytes after each "<" go through the parser, so they are not held to it.
  const page = s.waits.length - body.length - 'NO CARRIER\r'.length;
  const style = page + head.indexOf('<style>') + '<style>'.length;
  const raw = s.waits.slice(style + 1, style + css.length);
  assert.ok(Math.max(...raw) <= PERIOD, `a style byte waited ${Math.max(...raw)} instructions`);
});

test('a page cut off inside a style still ends', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('c.example\r'), SPACE, 0x30],
    answer: (line) => (line.endsWith('c.example')
      ? [['CONNECT\r', false], ['<a href="/n">N</a><style>p{', true], [pet('*cut short*\r'), true], ['NO CARRIER\r', false]]
      : fetched('<p>next</p>')),
  });
  s.run(2);
  assert.deepEqual(s.dialed, ['atdt https+tr://c.example', 'atdt https+tr://c.example/n']);
});

test('every link on the screen is a region where it is shown, the first chosen and in reverse', { skip }, () => {
  const s = new Session(assemble(), {
    keys: keysFor('n.example\r'),
    answer: () => fetched(`<p>Go to ${linked(3)} now</p>`),
  });
  s.run(1, ['mkeys']);
  const rows = s.lastScreen.split('\n');
  const regions = s.regions;
  assert.deepEqual(regions.map(({ row, col, len }) => rows[row].slice(col, col + len)), ['L0', 'L1', 'L2']);
  assert.equal(s.chosen, 0);
  assert.ok(s.reversed(regions[0]));
  assert.ok(!s.reversed(regions[1]));
});

test('a link wrapped onto two lines is chosen, and shown in reverse, as one', { skip }, () => {
  const long = 'all the words of a link too long for one line of the screen';
  const page = `<p>Before <a href="/w">${long}</a> <a href="/b">B</a></p>`;
  const at = (keys) => {
    const s = new Session(assemble(), { keys: [...keysFor('n.example\r'), ...keys], answer: () => fetched(page) });
    s.run(1, ['mkeys']);
    return s;
  };
  const s = at([]);
  const regions = s.regions;
  assert.equal(regions.length, 3);
  assert.deepEqual(regions.map((r) => r.link), [1, 1, 2]);
  assert.deepEqual(regions.map((r) => s.reversed(r)), [true, true, false]);
  // down skips the link's second line; up from the next comes back to its first
  const down = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), K_DOWN, K_RETURN],
    answer: (line) => fetched(line.endsWith('n.example') ? page : '<p>x</p>'),
  });
  down.run();
  assert.deepEqual(down.dialed.at(-1), 'atdt https+tr://n.example/b');
  const back = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), K_DOWN, K_UP, K_RETURN],
    answer: (line) => fetched(line.endsWith('n.example') ? page : '<p>x</p>'),
  });
  back.run();
  assert.deepEqual(back.dialed.at(-1), 'atdt https+tr://n.example/w');
});

test('cursor keys move the choice on a page, wrapping, and RETURN follows it', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), K_DOWN, K_DOWN, K_UP, K_RETURN, K_UP, K_RETURN],
    answer: (line) => fetched(line.endsWith('n.example') ? `<p>${linked(3)}</p>` : `<p>${linked(2, '/m')}</p>`),
  });
  s.run(3, ['mkeys']);
  // down, down, up: the second link; then on its page, up from the first: the last
  assert.deepEqual(s.dialed, ['atdt https+tr://n.example', 'atdt https+tr://n.example/l1', 'atdt https+tr://n.example/m1']);
});

test('on a screen dense with links, the first and the last regions follow', { skip }, () => {
  for (const [downs, want] of [[0, 0], [31, 31]]) {
    const s = new Session(assemble(), {
      keys: [...keysFor('n.example\r'), ...Array(downs).fill(K_DOWN), K_RETURN],
      answer: () => fetched(`<p>${linked(40)}</p>`),
    });
    s.run(2, ['mkeys']);
    assert.equal(s.regions.length, 32);
    assert.deepEqual(s.dialed, ['atdt https+tr://n.example', `atdt https+tr://n.example/l${want}`]);
  }
});

test('links with no text after a link do not take its place', { skip }, () => {
  const empty = Array.from({ length: 80 }, (_, i) => `<a href="/i${i}"></a>`).join('');
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), K_RETURN],
    answer: () => fetched(`<p><a href="/home">Home</a>${empty}</p>`),
  });
  s.run(2, ['mkeys']);
  assert.deepEqual(s.dialed, ['atdt https+tr://n.example', 'atdt https+tr://n.example/home']);
});

test('RETURN at the pager hangs up the page still coming and follows the link', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), K_DOWN, K_RETURN],
    answer: (line) => fetched(line.endsWith('n.example') ? linked(2) + paras(20000) : '<p>there</p>'),
  });
  s.run();
  assert.equal(s.aborted, 1);
  assert.deepEqual(s.dialed, ['atdt https+tr://n.example', 'atdt https+tr://n.example/l1']);
  assert.match(s.page, /^\fthere\n/);
});

test('R reloads the page, from the pager or the end of the page', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example/p\r'), K_R, K_R],
    answer: (line) => fetched(s.dialed.length === 1 ? paras(20000) : '<p>short</p>'),
  });
  s.run(2);
  assert.equal(s.aborted, 1);
  assert.deepEqual(s.dialed, Array(3).fill('atdt https+tr://n.example/p'));
});

test('only http:// and https:// are dialed with +tr', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...Array(8).fill(0x14), ...keysFor('HTTP://n.example\r'), 0x2f, ...Array(16).fill(0x14),
      ...keysFor('n.example:23\r')],
    answer: () => fetched('<p>x</p>'),
  });
  s.run(2);
  assert.deepEqual(s.dialed, ['atdt HTTP+tr://n.example', 'atdt n.example:23']);
});

test('the list holds more than a screen of links and scrolls with the cursor', { skip }, () => {
  const go = (keys) => {
    const s = new Session(assemble(), {
      keys: [...keysFor('n.example\r'), SPACE, ...keys],
      answer: (line) => fetched(line.endsWith('n.example') ? links(60) : '<p>x</p>'),
    });
    s.run(2);
    return s;
  };
  // down past the screen's last row: the next screen starts with the chosen one
  const down = go([...Array(30).fill(K_DOWN), K_RETURN]);
  assert.equal(down.dialed.at(-1), 'atdt https+tr://n.example/l30');
  assert.match(down.screen, new RegExp(`\f${list(24, 24)}\n${LIST.replace("?", "\\?")}`));
  // up from the first: the last, on a screen that ends with it
  const up = go([K_UP, K_RETURN]);
  assert.equal(up.dialed.at(-1), 'atdt https+tr://n.example/l59');
  assert.match(up.screen, new RegExp(`\f${list(24, 36)}\n${LIST.replace("?", "\\?")}`));
  // SPACE: the next screen of the list, its first chosen; a digit: one of the first ten
  assert.equal(go([SPACE, K_RETURN]).dialed.at(-1), 'atdt https+tr://n.example/l24');
  assert.equal(go([0x37]).dialed.at(-1), 'atdt https+tr://n.example/l7');
});

test('the list keeps at most 200 links, numbered to three digits', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), 0x51, ...Array(4).fill(SPACE), K_RETURN],
    answer: (line) => fetched(line.endsWith('n.example') ? links(260) : '<p>x</p>'),
  });
  s.run(2);
  assert.deepEqual(s.dialed.at(-1), 'atdt https+tr://n.example/l96');
  assert.match(s.screen, new RegExp(`\f${list(24, 96)}\n${LIST.replace("?", "\\?")}`));
  const kept = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), 0x51],
    answer: () => fetched(links(260)),
  });
  kept.run();
  assert.equal(kept.links.length, 200);
  assert.equal(kept.links[199], 'https://n.example/l199');
});

test('links too long for 200 to fit stop where the pool ends, each kept whole', { skip }, () => {
  // 119 bytes of URL and 37 of text a link: the pool is full before 200
  const href = (i) => `/${String(i).padStart(3, '0')}${'x'.repeat(97)}`;
  const page = Array.from({ length: 250 }, (_, i) => `<a href="${href(i)}">T${i} ${'y'.repeat(40)}</a>`).join(' ');
  const s = new Session(assemble(), { keys: [...keysFor('n.example\r'), 0x51], answer: () => fetched(page) });
  s.run();
  const { L, ram } = s;
  const n = s.links.length;
  assert.ok(n > 150 && n < 200, `${n} links kept`);
  assert.deepEqual(s.links, Array.from({ length: n }, (_, i) => `https://n.example${href(i)}`));
  let at = ram[L.txtplo + n - 1] | (ram[L.txtphi + n - 1] << 8);
  while (ram[at]) at++;
  assert.ok(at < 0xa000, `the last link's text ends at $${at.toString(16)}`);
  assert.equal(s.aborted, 1);
});

test('a link chosen at the pager on the page\'s last line is followed, with no list first', { skip }, () => {
  // the 24th line is still in the line buffer when the page ends
  const lines = Array.from({ length: 23 }, (_, i) => `line ${i}<br>`).join('');
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), K_RETURN, SPACE],
    answer: (line) => fetched(line.endsWith('n.example') ? `${lines}<a href="/x">X</a>` : '<p>x</p>'),
  });
  s.run();
  assert.deepEqual(s.dialed, ['atdt https+tr://n.example', 'atdt https+tr://n.example/x']);
  assert.equal(s.keys.length, 1);
});

test('back keeps the last ten URLs, and does nothing past them', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example/p0\r'), K_BACK, ...Array(12).fill(K_RETURN), ...Array(11).fill(K_BACK), K_R],
    answer: (line) => fetched(`<a href="/p${Number(line.slice(line.lastIndexOf('p') + 1)) + 1}">next</a>`),
  });
  s.run(24, ['mkeys']);
  const want = [...Array.from({ length: 13 }, (_, i) => i), ...Array.from({ length: 10 }, (_, i) => 11 - i), 2];
  assert.deepEqual(s.dialed.map((l) => l.slice(l.lastIndexOf('/') + 1)), want.map((i) => `p${i}`));
  assert.equal(s.keys.length, 0);
});

test('left arrow goes back through the URLs followed, reloading each', { skip }, () => {
  const pages = { a: '<a href="/b">to B</a>', b: '<a href="/c">to C</a>', c: '<p>C</p><a href="/d">to D</a>' };
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example/a\r'), K_RETURN, K_RETURN, K_BACK, K_BACK],
    answer: (line) => fetched(pages[line.at(-1)]),
  });
  s.run(5, ['mkeys']);
  assert.deepEqual(s.dialed.map((l) => l.at(-1)), ['a', 'b', 'c', 'b', 'a']);
});

test('a key held or bouncing at the end of one screen does not page the next', { skip }, () => {
  const hold = 3 * SECOND;
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), SPACE, SPACE],
    answer: () => fetched(paras(60) + links(1)),
    hold,
  });
  s.run(3, ['mkeys']);
  const [first, second] = s.keyReads.slice(-2);
  assert.ok(second - first >= hold, `the second SPACE taken ${second - first} steps after the first`);
});

test('a cursor key held in the list scrolls on past the screen\'s edge', { skip }, () => {
  const hold = 3 * SECOND;
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), SPACE, ...Array(30).fill(K_DOWN), K_RETURN],
    answer: (line) => fetched(line.endsWith('n.example') ? links(60) : '<p>x</p>'),
    hold,
  });
  s.run(2);
  assert.equal(s.dialed.at(-1), 'atdt https+tr://n.example/l30');
  const downs = s.keyReads.slice(-31, -1);
  const gaps = downs.slice(1).map((at, i) => at - downs[i]);
  assert.ok(Math.max(...gaps) < hold, `a held CRSR waited ${Math.max(...gaps)} steps`);
});

test('a SPACE held into the list, or in it, pages it only once a press', { skip }, () => {
  const hold = 3 * SECOND;
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), SPACE, SPACE, SPACE, K_RETURN],
    answer: (line) => fetched(line.endsWith('n.example') ? links(60) : '<p>x</p>'),
    hold,
  });
  s.run(2);
  assert.equal(s.dialed.at(-1), 'atdt https+tr://n.example/l48');
  const reads = s.keyReads.slice(-4);
  const gaps = reads.slice(1).map((at, i) => at - reads[i]);
  assert.ok(Math.min(...gaps) >= hold, `keys taken ${gaps.join(', ')} steps apart`);
});

// Screen memory's row as text, from screen codes in the lower-case set; the
// cursor block is "#".
const row = (ram, r) => Array.from(ram.subarray(0x0400 + r * 40, 0x0400 + r * 40 + 40), (c) => {
  if (c === 0xa0) return '#';
  if (c >= 0x01 && c <= 0x1a) return String.fromCharCode(c + 0x60);
  if (c >= 0x41 && c <= 0x5a) return String.fromCharCode(c);
  if (c === 0x64) return '_';
  return c >= 0x20 && c < 0x40 ? String.fromCharCode(c) : '?';
}).join('');

test('the URL line shows what is typed, and a block where the next character goes', { skip }, () => {
  const s = new Session(assemble(), { keys: keysFor('Ab.example/x_\r'), answer: () => fetched('<p>x</p>') });
  s.run();
  assert.equal(row(s.ram, s.ram[s.L.erow]), 'url: https://Ab.example/x_#'.padEnd(40));
});

test('/ at the pager hangs up the page, and the URL line recalls the last URLs', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example/a\r'), 0x2f, K_UP, K_UP, 0x14, ...keysFor('b\r')],
    answer: (line) => fetched(line.endsWith('/a') ? paras(20000) : '<p>b</p>'),
  });
  s.run();
  assert.equal(s.aborted, 1);
  assert.deepEqual(s.dialed, ['atdt https+tr://n.example/a', 'atdt https+tr://n.example/b']);
  // down past the newest comes back to the line as typed
  const t = new Session(assemble(), {
    keys: [...keysFor('n.example/a\r'), 0x2f, ...keysFor('x'), K_UP, K_DOWN, K_DOWN, K_RETURN],
    answer: () => fetched('<p>a</p>'),
  });
  t.run(2);
  assert.deepEqual(t.dialed, ['atdt https+tr://n.example/a', 'atdt https+tr://x']);
});

test('? shows the keys over the page until a key, which then acts on the page as before', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), 0x3f, SPACE, K_DOWN, K_RETURN],
    answer: (line) => fetched(line.endsWith('n.example') ? `<p>${linked(2)}</p>` : '<p>x</p>'),
  });
  s.run();
  assert.match(s.screen, /\fBrowse keys\n/);
  assert.deepEqual(s.dialed, ['atdt https+tr://n.example', 'atdt https+tr://n.example/l1']);
  assert.equal(s.keys.length, 0);
});

test('links next to each other show with a space between them', { skip }, () => {
  const s = new Session(assemble(), {
    keys: keysFor('n.example\r'),
    answer: () => fetched(`<p>${links(3)} <a href="/x">X</a>,<a href="/y">Y</a></p>`),
  });
  s.run(1, ['mkeys']);
  assert.match(s.page, /^\fL0 L1 L2 X,Y\n/);
  assert.deepEqual(s.regions.map((r) => r.len), [2, 2, 2, 1, 1]);
});

test('the keys page ends with its last line and puts the screen back under it', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), 0x3f, SPACE],
    answer: () => fetched(`<p>${linked(2)}</p>`),
    cls: true,
  });
  s.run(1, ['help']);
  const before = s.ram.slice(0x0400, 0x07e8);
  assert.ok(s.reversed(s.regions[0]));
  s.run(1, ['mkeys']);
  assert.match(s.lastScreen, /Typing a URL:\n CRSR up and down {2}the last URLs\n DEL delete {2}RETURN go {2}STOP no field\n\nAny key to go back$/);
  assert.deepEqual(s.ram.slice(0x0400, 0x07e8), before);
  assert.equal(s.keys.length, 0);
});

test('the URL line recalls across the end of the history ring', { skip }, () => {
  const keys = keysFor('u0.example\r');
  for (let i = 1; i < 12; i++) keys.push(0x2f, ...keysFor(`u${i}.example\r`));
  keys.push(0x2f, K_UP, K_UP, K_UP, K_RETURN);
  const s = new Session(assemble(), { keys, answer: () => fetched('<p>x</p>') });
  s.run(13);
  assert.equal(s.ram[s.L.erow], 21);
  assert.equal(s.dialed.at(-1), 'atdt https+tr://u9.example');
  assert.equal(s.keys.length, 0);
});

test('RUN/STOP while a download is saving hangs it up and says it stopped', { skip }, () => {
  const s = new Session(assemble(), {
    keys: keysFor('n.example/f.zip\r'),
    // the modem's page for a file it saves, then nothing until the file is in
    answer: () => [[pet('\rTrying host...\r'), false], ['CONNECT\r', false],
      ['<title>f.zip</title><p>Saving to /WebGet/f1.zip, expecting 900000 bytes.</p>', true]],
    stopAt: 6 * SECOND,
  });
  s.run();
  assert.equal(s.aborted, 1);
  assert.match(s.page, /^\ff\.zip\n\nSaving to \/WebGet\/f1\.zip, expecting\n900000 bytes\.\n\n\*stopped\*\n/);
});

test('RUN/STOP on a page still coming stops it, keeping its links', { skip }, () => {
  const s = new Session(assemble(), {
    keys: keysFor('n.example\r'),
    answer: () => [[pet('\rTrying host...\r'), false], ['CONNECT\r', false], [`<p>${linked(2)}</p>`, true]],
    stopAt: 6 * SECOND,
  });
  s.run(1, ['mkeys']);
  assert.equal(s.aborted, 1);
  assert.match(s.page, /^\fL0 L1\n\n\*stopped\*\n/);
  assert.deepEqual(s.links, ['https://n.example/l0', 'https://n.example/l1']);
});

test('RUN/STOP at the pager hangs up the page still coming and says it stopped', { skip }, () => {
  const rest = paras(20000);
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), 0x03],
    answer: () => fetched(links(2) + rest),
  });
  s.run(2, ['mkeys']);
  assert.equal(s.aborted, 1);
  assert.ok(s.bodyRead < rest.length / 4, `${s.bodyRead} of ${rest.length} page bytes read`);
  assert.match(s.page, /\n\*stopped\*\n/);
  assert.deepEqual(s.links, ['https://n.example/l0', 'https://n.example/l1']);
});

// The bottom row's text, from screen memory: what status writes there.
const bottomRow = (s) => Array.from(s.ram.slice(0x0400 + 960, 0x0400 + 1000), (c) => {
  c &= 0x7f;
  if (c >= 1 && c <= 26) return String.fromCharCode(c + 0x60);
  return String.fromCharCode(c);
}).join('').trimEnd();

test('the home page on the card loads first, and H goes back to it', { skip }, () => {
  const s = new Session(assemble(), {
    home: '<title>Home</title><p>Welcome <a href="/TeensyTLS/html/sites.html">Sites</a></p>',
    keys: [K_RETURN, 0x48],
    answer: (line) => fetched(line.endsWith('sites.html') ? '<p>sites</p><a href="h.html">h</a>' : '<p>x</p>'),
  });
  s.run(3, ['mkeys']);
  assert.equal(s.homeDials, 0);
  assert.deepEqual(s.dialed, [HOME, 'atdt file+tr:///TeensyTLS/html/sites.html', HOME]);
  assert.match(s.screen, /\fHome\n\nWelcome Sites\n/);
});

test('without a home page, the start is the greeting and its URL line', { skip }, () => {
  const s = new Session(assemble(), { keys: keysFor('a.example\r'), answer: () => fetched('<p>a</p>') });
  s.run();
  assert.equal(s.homeDials, 1);
  assert.deepEqual(s.dialed, ['atdt https+tr://a.example']);
  assert.match(s.screen, /Browse: web pages as text/);
});

test('file:// URLs dial with +tr, and their links resolve on the card', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...Array(8).fill(0x14), ...keysFor('file:///Games/\r'), SPACE],
    answer: () => fetched('<a href="file:///Games/A%20B.txt">A B.txt</a><a href="sub/">sub/</a><a href="/x.html">x</a>'),
  });
  s.run();
  assert.deepEqual(s.dialed, ['atdt file+tr:///Games/']);
  assert.deepEqual(s.links, ['file:///Games/A%20B.txt', 'file:///Games/sub/', 'file:///x.html']);
});

test('a <base> from the modem names where the page came from, for its links, R and back', { skip }, () => {
  const s = new Session(assemble(), {
    keys: [...keysFor('short.example\r'), SPACE, K_R, SPACE],
    answer: (line) => fetched(line.endsWith('short.example')
      ? '<base href="https://long.example/dir/page"><a href="rel">r</a><a href="/abs">a</a>'
      : '<p>again</p><a href="z">z</a>'),
  });
  s.run(1);
  assert.deepEqual(s.links, ['https://long.example/dir/rel', 'https://long.example/abs']);
  s.run(2);
  assert.deepEqual(s.dialed, ['atdt https+tr://short.example', 'atdt https+tr://long.example/dir/page']);
  // one too long for the URL line, or not http(s):// or file://, is not taken
  const t = new Session(assemble(), {
    keys: [...keysFor('b.example/d/p\r'), SPACE],
    answer: () => fetched(`<base href="https://x/${'y'.repeat(120)}"><base href="javascript:x"><a href="q">q</a>`),
  });
  t.run();
  assert.deepEqual(t.links, ['https://b.example/d/q']);
});

const FORM = '<form action="/rewrite"><input type="hidden" name="t" value="https://html.duckduckgo.com/html/?q=%s">' +
  '<input type="text" name="q" placeholder="Search"><input type="hidden" name="x" value="a&amp;b"></form><p>after</p>';

test('a form shows its text field as a link, and sends hidden fields and the text as GET', { skip }, () => {
  const s = new Session(assemble(), {
    home: FORM,
    keys: [K_RETURN, ...keysFor('C64 games!\r')],
    answer: () => fetched('<p>results</p>'),
  });
  s.run(1, ['emkeys']);
  assert.match(s.screen, /\f\[Search\]\n\nafter\n/);
  assert.deepEqual(s.dialed, [HOME,
    'atdt file+tr:///rewrite?t=https://html.duckduckgo.com/html/%3Fq%3D%25s&x=a%26b&q=C64+games%21']);
});

test('the home page shipped for the card sends each of its searches through /rewrite', { skip }, () => {
  const page = fs.readFileSync(path.join(root, 'Source', 'C64', 'TeensyTLS', 'html', 'index.html'), 'latin1');
  const templates = [...page.matchAll(/name="t" value="([^"]*)"/g)].map((m) => m[1].replaceAll('&amp;', '&'));
  assert.equal(templates.length, 4);
  templates.forEach((t, i) => {
    const s = new Session(assemble(), {
      home: page,
      keys: [...Array(i).fill(K_DOWN), K_RETURN, ...keysFor('c64 owner/x\r')],
      answer: () => fetched('<p>r</p>'),
    });
    s.run(1, ['emkeys']);
    const enc = t.replace(/[^A-Za-z0-9\-._~/:]/g, (c) => `%${c.charCodeAt(0).toString(16).toUpperCase().padStart(2, '0')}`);
    assert.deepEqual(s.dialed, [HOME, `atdt file+tr:///rewrite?t=${enc}&q=c64+owner/x`]);
  });
});

test('a form\'s field takes no more than its URL has room for, and RUN/STOP leaves it unsent', { skip }, () => {
  // 111 of the URL line's 119 before the text: 8 left, a "!" taking three
  const action = `https://s.example/${'p'.repeat(90)}`;
  const s = new Session(assemble(), {
    home: `<form action="${action}"><input name=q></form><a href="/l">l</a>`,
    keys: [K_RETURN, ...keysFor('aaaaaa!b!cd'), K_RETURN],
    answer: () => fetched('<p>r</p>'),
  });
  s.run(1, ['emkeys']);
  assert.deepEqual(s.dialed, [HOME, `atdt https+tr://s.example/${'p'.repeat(90)}?q=aaaaaabc`]);
  const t = new Session(assemble(), {
    home: FORM,
    keys: [K_RETURN, ...keysFor('x'), 0x03, K_DOWN],
    answer: () => fetched('<p>r</p>'),
    cls: true,
  });
  t.run(1, ['mkeys']);
  const before = t.ram.slice(0x0400, 0x07e8);
  assert.throws(() => t.run(1, ['dial'], t.steps + 3_000_000), /no menu/);
  assert.equal(t.keys.length, 0);
  assert.deepEqual(t.dialed, [HOME]);
  assert.deepEqual(t.ram.slice(0x0400, 0x07e8), before);
});

test('B at the pager shows the screens before, their links chosen as there, and SPACE comes back', { skip }, () => {
  const page = Array.from({ length: 60 }, (_, i) => `<p><a href="/s${i}">s${i}</a></p>`).join('');
  const s = new Session(assemble(), {
    keys: [...keysFor('n.example\r'), SPACE, 0x42, 0x42],
    answer: () => fetched(page + paras(20000)),
    cls: true,
  });
  // The harness prints to no screen RAM, so the first screen is painted here before it is kept:
  // letters and the four colors a slot keeps, the link regions left as browse drew them.
  const view = () => [s.ram.slice(0x0400, 0x0400 + 960), s.ram.slice(0xd800, 0xd800 + 960).map((c) => c & 0x0f)];
  s.run(1, ['more', 'mkeys']);
  const inRegion = (i) => s.regions.some(({ row, col, len }) => i >= row * 40 + col && i < row * 40 + col + len);
  for (let i = 0; i < 960; i++) {
    if (inRegion(i)) continue;
    s.ram[0x0400 + i] = 1 + (i % 26);
    s.ram[0xd800 + i] = [1, 3, 7, 15][i % 4];
  }
  const first = view();
  const firstRegions = s.regions;
  s.run(2, ['mkeys']);           // the first screen's prompt, as the stop left it, then the second's
  const second = view();
  assert.notDeepEqual(second, first);
  // B returns to mkeys without passing more, so run on until the keys are gone
  assert.throws(() => s.run(1, ['dial'], s.steps + 2_000_000), /no menu/);
  assert.equal(s.keys.length, 0);
  assert.deepEqual(s.regions, firstRegions);
  // a kept screen's first link is chosen, as Q's list would have it: reversed, all else as kept
  assert.ok(s.reversed(s.regions[0]));
  const back = view();
  for (let i = 0; i < 960; i++) if (inRegion(i)) back[0][i] = first[0][i];
  assert.deepEqual(back, first);
  assert.equal(bottomRow(s), '');
  assert.ok(s.screen.endsWith(BACK));
  s.keys.push(SPACE);
  assert.throws(() => s.run(1, ['dial'], s.steps + 2_000_000), /no menu/);
  assert.deepEqual(view(), second);
  assert.ok(s.screen.endsWith(MORE));
});
