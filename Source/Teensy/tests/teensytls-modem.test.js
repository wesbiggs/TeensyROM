// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'teensytls_modem_harness.cpp');
const TEENSYROM_HANDLER = path.join(import.meta.dirname, '../MinimalBoot/Common/IO_Handlers/IOH_TeensyROM.c');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'teensytls-modem-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE],
    { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(lines) {
  const ran = spawnSync(harness(), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean).map(Number);
}

// The main image's table, as the source spells it: one "/* n ... */ value," entry a line.
function mainImageTable() {
  const source = fs.readFileSync(TEENSYROM_HANDLER, 'utf8');
  const body = source.match(/uint8_t ASCIItoPETSCII\[128\]\s*=\s*\{([\s\S]*?)\n\};/);
  assert.ok(body, 'ASCIItoPETSCII not found in IOH_TeensyROM.c');
  const values = [...body[1].matchAll(/\*\/\s*(\d+)/g)].map((match) => Number(match[1]));
  assert.equal(values.length, 128);
  return values;
}

test('the modem converts to PETSCII as the main image does, so its messages read the same', { skip }, () => {
  assert.deepEqual(run(['petscii']), mainImageTable());
});

test('a typed key keeps its case where the SwiftLink lower-cases it, and only there', { skip }, () => {
  const kept = (key) => run([`case ${key.toString(16)}`])[0];
  const stock = (key) => { let c = key & 0x7f; if (c & 0x40) c |= 0x20; return c; };   // SwiftTxBufToLcaseASSCII
  assert.equal(kept(0x41), 'a'.charCodeAt(0));   // unshifted A: lower case on the C64's text screen
  assert.equal(kept(0x5a), 'z'.charCodeAt(0));
  assert.equal(kept(0xc1), 'A'.charCodeAt(0));   // shifted
  assert.equal(kept(0xda), 'Z'.charCodeAt(0));
  assert.equal(kept(0x5f), '_'.charCodeAt(0));   // left arrow
  for (let key = 0; key < 256; key++) {
    if ((key >= 0x41 && key <= 0x5a) || (key >= 0xc1 && key <= 0xda) || key === 0x5f) continue;
    assert.equal(kept(key), stock(key), `key $${key.toString(16)}`);
  }
});

test('the case-kept line stores a key where the SwiftLink stores it, and skips a backspace where it does', { skip }, () => {
  const stock = (offset, key) => { let c = key & 0x7f; if (c & 0x40) c |= 0x20; return !(offset && (c === 0x08 || c === 0x14)); };
  const lines = [];
  for (const offset of [0, 1, 40]) for (let key = 0; key < 256; key++) lines.push(`stored ${offset} ${key.toString(16)}`);
  const got = run(lines);
  let i = 0;
  for (const offset of [0, 1, 40]) for (let key = 0; key < 256; key++) {
    assert.equal(got[i++], stock(offset, key) ? 1 : 0, `offset ${offset} key $${key.toString(16)}`);
  }
  assert.equal(got[256 + 0x14], 0);   // DEL
  assert.equal(got[256 + 0x94], 0);   // INST, which the SwiftLink also takes as DEL
  assert.equal(got[0x14], 1);         // nothing to delete at the start of a line
});

test('a .tls file is empty or a program DMA can place between the screen and I/O', { skip }, () => {
  const size = (n) => run([`size ${n}`])[0];
  const place = (load, len) => run([`place ${load.toString(16)} ${len.toString(16)}`])[0];
  assert.equal(size(0), 1);
  assert.equal(size(1), 0);
  assert.equal(size(2), 0);   // a load address and nothing to load
  assert.equal(size(3), 1);
  assert.equal(size(0xd000 - 0x0400 + 2), 1);
  assert.equal(size(0xd000 - 0x0400 + 3), 0);
  assert.equal(place(0x0801, 1), 1);
  assert.equal(place(0x0400, 0xcc00), 1);
  assert.equal(place(0x03ff, 1), 0);
  assert.equal(place(0x0801, 0xd000 - 0x0801), 1);
  assert.equal(place(0x0801, 0xd000 - 0x0800), 0);   // its last byte would be I/O
  assert.equal(place(0xcfff, 1), 1);
  assert.equal(place(0xc000, 0x1001), 0);
});

// HtmlStrip over `html`, fed `chunk` bytes a call, as text.
function strip(html, chunk = 1 << 16) {
  const hex = Buffer.from(html, 'utf8').toString('hex');
  const ran = spawnSync(harness(), { input: `strip ${chunk} ${hex}\n`, encoding: 'utf8', maxBuffer: 1 << 24 });
  assert.equal(ran.status, 0, ran.status === 3 ? 'a call wrote past 2 * n + Slack' : ran.stderr);
  return Buffer.from(ran.stdout.trim(), 'hex').toString('utf8');
}

test('https+tr:// keeps the tags the C64 browser uses, with only an <a>\'s href', { skip }, () => {
  const page = `<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><title>Top  Story</title>
<link rel="stylesheet" href="/s.css"><style>p { color: red } a > b {}</style>
<script>if (a < b && "</p>") document.write("<p>x</p>");</script></head>
<body class="x"><!-- note > with -- dashes -->
<h1 id="t">Head <span class="k">line</span></h1>
<p data-x='1'>One &amp;   two<br/>three <b>bold</b></p>
<a class="c" href="/story?id=1&amp;b=2" target=_blank>Story</a> <A HREF=next.html>Next</A>
<a href='say "hi"'>Quote</a> <a name="x">Anchor</a>
<img src="a.png" alt="A  photo"> <img src="b.png">
<table><tr><td>a</td><td>b</td></tr></table>
<svg viewBox="0 0 1 1"><svg><title>icon</title></svg><path d="M0"/></svg>after
<iframe src="ad"><p>no frames</p></iframe><select><option>pick</option></select>
<?xml x?><custom-tag>kept text</custom-tag>
</body></html>`;
  assert.equal(strip(page), '<head><title>Top Story</title> </head><body><h1>Head line</h1> ' +
    '<p>One &amp; two<br>three bold</p> <a href="/story?id=1&amp;b=2">Story</a> <a href="next.html">Next</a> ' +
    `<a href='say "hi"'>Quote</a> <a>Anchor</a> A photo <table><tr>a b </tr></table>after kept text </body>`);
});

test('https+tr:// gives the same page however the bytes are split', { skip }, () => {
  const page = '<p>a <a href="/x" class=y>b</a></p><script>"</scr" + "ipt>"</script><style>x</style >' +
    '<!-- c --><img alt="d e">f<svg><svg/></svg>g<td>h</td>&lt;<x';
  const whole = strip(page);
  assert.equal(whole, '<p>a <a href="/x">b</a></p>d efg h &lt;');   // "<x" is a tag not yet ended
  for (const chunk of [1, 2, 3, 5, 7, 13]) assert.equal(strip(page, chunk), whole, `chunk ${chunk}`);
});

test('https+tr:// never writes past its bound, whatever the input', { skip }, () => {
  // Hrefs past HrefMax, alt text past AltMax, short tags that grow, and noise.
  const long = `<a href="${'x'.repeat(300)}">l</a><img alt="${'y '.repeat(200)}">`;
  const grow = '<a href=x>'.repeat(400);
  let seed = 1;
  const noise = Array.from({ length: 6000 }, () => {
    seed = (seed * 1103515245 + 12345) & 0x7fffffff;
    return '<a href=/="\'> !-/'[seed % 18];
  }).join('');
  for (const chunk of [1, 64, 1024]) {
    assert.match(strip(long, chunk), /^<a>l<\/a>y y y/);
    assert.equal(strip(grow, chunk), '<a href="x">'.repeat(400));
    strip(noise, chunk);
  }
});

test('https+tr:// keeps a form\'s action and its inputs\' type, name, value and placeholder', { skip }, () => {
  const page = '<form class="f" action="/search" method=get><label>Find</label>' +
    '<input type=hidden name=t value="https://x/?q=%s" id=z><INPUT TYPE="text" Name=q size=20 placeholder=\'Say "hi"\' autofocus>' +
    `<input type=submit value=Go onclick="go()"><input name=both value="'&quot;" value=x><input name=b value=1 name=c></form>`;
  assert.equal(strip(page), '<form action="/search">Find<input type="hidden" name="t" value="https://x/?q=%s">' +
    `<input type="text" name="q" placeholder='Say "hi"'><input type="submit" value="Go">` +
    `<input name="both" value="'&quot;"><input name="b" value="1"></form>`);
  // a value past ValueMax is left out, the rest kept; an <a>'s action is not kept
  assert.equal(strip(`<input name=n value="${'v'.repeat(201)}" type=text><a action=x href=y>`),
    '<input name="n" type="text"><a href="y">');
  for (const chunk of [1, 3, 7]) assert.equal(strip(page, chunk), strip(page), `chunk ${chunk}`);
});

test('https+tr:// ends a script at its end tag after a stray "<"', { skip }, () => {
  // As a browser's script data state does: a "<" that starts no end tag is
  // script text, and the byte after it is read again.
  assert.equal(strip('<script>a<</script><p>x</p>'), '<p>x</p>');
  assert.equal(strip('<style>a</b</style><p>y</p>'), '<p>y</p>');
});

const lines = (input) => {
  const ran = spawnSync(harness(), { input: input.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split('\n').slice(0, -1);
};

test('a +tr fetch is a page for text/* and XHTML, and saved for any other type', { skip }, () => {
  const page = (value) => run([`text ${value}`])[0] === 1;
  for (const value of [' text/html; charset=utf-8', 'TEXT/PLAIN', '\ttext/css', ' application/xhtml+xml']) {
    assert.ok(page(value), value);
  }
  for (const value of [' application/zip', ' application/octet-stream', ' image/png', ' application/json', ' texts/x', '']) {
    assert.ok(!page(value), value);
  }
});

test('a saved file\'s name reaches the browser as HTML text, cut to fit', { skip }, () => {
  assert.deepEqual(lines(['html 64 a&b<c>.zip', 'html 64 plain.d64']), ['a&amp;b&lt;c>.zip', 'plain.d64']);
  // an entity that would not fit whole is left out, never cut
  assert.deepEqual(lines(['html 6 ab&cd', 'html 8 ab&cd', 'html 1 x']), ['ab', 'ab&amp;', '']);
});

test('a saved file that would replace one is numbered before its extension, cut to fit', { skip }, () => {
  assert.deepEqual(lines(['number 256 1 game.d64', 'number 256 12 a.tar.gz', 'number 256 3 README', 'number 256 999 .zip']),
    ['game1.d64', 'a.tar12.gz', 'README3', '.zip999']);
  // the stem gives way, never the number or the extension
  assert.deepEqual(lines(['number 10 10 abcdef.zip', 'number 9 10 abcdef.zip', 'number 8 10 abcdef.zip', 'number 7 10 abcdef.zip']),
    ['abc10.zip', 'ab10.zip', 'a10.zip', '-']);
  const long = 'x'.repeat(250) + '.prg';
  assert.equal(lines([`number 256 999 ${long}`])[0], 'x'.repeat(248) + '999.prg');
});

test('a file:// path decodes its escapes, and refuses one that is bad or a control character', { skip }, () => {
  assert.deepEqual(lines(['decode 0 /My%20Games/a+b.d64', 'decode 1 c64+games%21', 'decode 0 /x%2', 'decode 0 /x%zz',
    'decode 0 /a%00b', 'decode 0 /a%0Ab', 'decode 0 %e2%80%99']), ['/My Games/a+b.d64', 'c64 games!', '-', '-', '-', '-', '’']);
});

test('the rewrite pseudo-CGI puts the query, URL-encoded, where its template says', { skip }, () => {
  assert.deepEqual(lines([
    'rewrite 256 t=https://html.duckduckgo.com/html/?q=%25s&q=c64+%26+vic',
    'rewrite 256 q=sensoriumembedded/teensyrom&t=https%3A%2F%2Fgithub.com%2F%25s%2Freleases',
    'rewrite 256 t=https://csdb.dk/search/?seinsel=all&search=%25s',
    'rewrite 256 t=https://x/%25s/%25s&q=a b',
    'rewrite 256 t=file:///docs/%25s.txt&q=read+me',
  ]), [
    'https://html.duckduckgo.com/html/?q=c64%20%26%20vic',
    'https://github.com/sensoriumembedded/teensyrom/releases',
    'https://csdb.dk/search/?seinsel=all',   // an unencoded "&" ends t
    'https://x/a%20b/a%20b',                 // every %s, a space encoded
    'file:///docs/read%20me.txt',
  ]);
  // no template, one that is no URL here, and one that would not fit
  assert.deepEqual(lines(['rewrite 256 q=x', 'rewrite 256 t=javascript:%25s&q=x', 'rewrite 256 t=mailto:a',
    'rewrite 21 t=https://x/?q=%25s&q=abcdefgh', 'rewrite 22 t=https://x/?q=%25s&q=abcdefgh']),
    ['-', '-', '-', '-', 'https://x/?q=abcdefgh']);
});

test('a file on the card is a page, text or neither by its extension', { skip }, () => {
  assert.deepEqual(lines(['kind /a/index.html', 'kind /a/INDEX.HTM', 'kind /readme.txt', 'kind /x.NFO', 'kind /game.d64',
    'kind /a.html/file', 'kind /noext', 'kind /a.ht', 'kind /a.htmlx']), ['0', '0', '1', '1', '2', '2', '2', '2', '2']);
});

test('a text file reaches the browser as HTML: entities for & and <, a <br> for each line ending', { skip }, () => {
  assert.deepEqual(lines(['text2html a<b & c\\r\\nd\\re\\nf\\n\\ng']), ['a&lt;b &amp; c<br>d<br>e<br>f<br><br>g']);
});
