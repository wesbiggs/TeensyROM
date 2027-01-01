#!/usr/bin/env node
// SPDX-License-Identifier: MIT
// Names the 6502 PCs a TeensyCPU profile prints to USB serial ("pc $A7AC-$A7AF 1234"), by the
// routines in VICE's C64 symbol file, and sums them by routine.
//
//   node tools/basic-accel/pc-profile.mjs [LOG] [--top N]
//
// LOG is the serial output, or standard input; the last profile in it is read. The symbols are
// VICE's c64mem.sym, looked for where VICE installs its C64 ROMs, or at $VICE_SYMBOLS; without
// them each ROM PC is its own row. A 4-byte range that straddles two routines counts for the
// first.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

export function findSymbols() {
  const candidates = [
    process.env.VICE_SYMBOLS,
    ...['/usr/share/vice', '/usr/lib/vice', '/usr/local/share/vice', '/opt/homebrew/share/vice', path.join(os.homedir(), '.local/share/vice')]
      .map((dir) => path.join(dir, 'C64', 'c64mem.sym')),
  ].filter(Boolean);
  const file = candidates.find((f) => fs.existsSync(f));
  return file ? parseSymbols(fs.readFileSync(file, 'utf8')) : [];
}

// VICE's "al C:a7ae .bNEWSTT" lines, ROM addresses only, in address order
export function parseSymbols(text) {
  return [...text.matchAll(/^al (?:C:)?([0-9a-f]{4}) \.(\w+)/gim)]
    .map((m) => ({ at: parseInt(m[1], 16), name: m[2].replace(/^[bk](?=[A-Z])/, '') }))
    .filter((s) => (s.at >= 0xa000 && s.at < 0xc000) || s.at >= 0xe000)
    .sort((a, b) => a.at - b.at);
}

// The last profile's PC lines: { samples, rows: [{ from, to, n }], other }
export function parseProfile(text) {
  const start = text.lastIndexOf('6502 PCs:');
  if (start < 0) return null;
  const body = text.slice(start);
  const samples = Number(/6502 PCs: (\d+) samples/.exec(body)[1]);
  const rows = [...body.matchAll(/^\s*pc \$([0-9a-f]{4})-\$([0-9a-f]{4}) (\d+)/gim)]
    .map((m) => ({ from: parseInt(m[1], 16), to: parseInt(m[2], 16), n: Number(m[3]) }));
  const other = /^\s*pc other (\d+)/im.exec(body);
  return { samples, rows, other: other ? Number(other[1]) : 0 };
}

const hex = (n) => '$' + n.toString(16).toUpperCase().padStart(4, '0');

function nameOf(row, symbols) {
  if (row.to - row.from === 0xff) return row.from === 0 ? 'page $00 (CHRGET is there)' : `RAM ${hex(row.from)}`;
  let found = null;
  for (const s of symbols) {
    if (s.at > row.from) break;
    found = s;
  }
  // a symbol more than a page back is more likely an unnamed routine than the same one
  return found && row.from - found.at < 0x100 ? `${found.name} ${hex(found.at)}` : `${hex(row.from)}`;
}

// Rows summed by routine, most samples first: [{ name, n, rows }]
export function byRoutine(profile, symbols) {
  const groups = new Map();
  for (const row of profile.rows) {
    const name = nameOf(row, symbols);
    const g = groups.get(name) ?? { name, n: 0, rows: [] };
    g.n += row.n;
    g.rows.push(row);
    groups.set(name, g);
  }
  return [...groups.values()].sort((a, b) => b.n - a.n);
}

function main(argv) {
  let top = 40, file = null;
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === '--top') top = Number(argv[++i]);
    else file = argv[i];
  }
  const profile = parseProfile(fs.readFileSync(file ?? 0, 'utf8'));
  if (!profile) {
    console.error('no "6502 PCs:" profile in the input');
    process.exit(1);
  }
  const symbols = findSymbols();
  if (!symbols.length) console.error('no VICE c64mem.sym found (set VICE_SYMBOLS): ROM PCs are not named');
  const pct = (n) => (100 * n / profile.samples).toFixed(1).padStart(5) + '%';
  console.log(`${profile.samples} samples, a sample each 2048 emulated 6502 cycles or so`);
  for (const g of byRoutine(profile, symbols).slice(0, top)) {
    const hot = g.rows.sort((a, b) => b.n - a.n).slice(0, 3).map((r) => `${hex(r.from)} ${pct(r.n).trim()}`).join(', ');
    console.log(`${pct(g.n)}  ${g.name.padEnd(30)} ${g.rows.length > 1 ? hot : ''}`);
  }
  console.log(`${pct(profile.other)}  (PCs under 0.1% each)`);
}

if (import.meta.url === pathToFileURL(process.argv[1]).href) main(process.argv.slice(2));
