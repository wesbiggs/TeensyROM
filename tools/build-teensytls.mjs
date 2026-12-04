#!/usr/bin/env node
// SPDX-License-Identifier: MIT
//
// Build the TeensyTLS extension host and everything a card needs to run it:
//
//   npm run build:teensytls [-- [--label <name>] [--ccache]]
//
// writes build/teensytls/TeensyTLS_<label>/, laid out as it goes on the SD card,
// and TeensyTLS_<label>.zip beside it:
//
//   TeensyROM+_<ver>_TeensyTLS.TRH   the host; install it from the TR menu
//   VMS/WWW/                         the package that claims .www and .tls: its
//                                    manifest, WebGet client cartridge, ca.pem,
//                                    and the module the package format requires,
//                                    which this host never runs
//   TeensyTLS Downloader.www         an empty list, which opens WebGet's prompt
//   basic.tls                        empty: BASIC with the SwiftLink modem
//   TeensyTLS Terminal.tls           a dumb terminal for the modem (tlsterm.a)
//   TeensyTLS Web Browser.tls        a text-only web browser over the modem (browse.a)
//   TeensyTLS/html/index.html        the browser's home page, read from the card
//   README.txt
//
// The label defaults to `git describe` against TeensyTLS_v* tags. --ccache is passed
// to the firmware build.
import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { scanArgs } from './lib/cli-args.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const out = path.join(root, 'build', 'teensytls');
const hostDir = path.join(root, 'Source', 'Teensy', 'TeensyTLS');

const { option, flag } = scanArgs(process.argv.slice(2), { options: ['--label'], flags: ['--ccache'] });

function run(command, args) {
  console.log(`\n$ ${command} ${args.join(' ')}`);
  const result = spawnSync(command, args, { cwd: root, stdio: 'inherit' });
  if (result.status !== 0) throw new Error(`${command} failed (${result.error ?? `exit ${result.status}`})`);
}

function describe() {
  const result = spawnSync('git', ['describe', '--tags', '--match', 'TeensyTLS_v*', '--always', '--dirty'],
    { cwd: root, encoding: 'utf8' });
  if (result.status !== 0) throw new Error('git describe failed; pass --label');
  return result.stdout.trim().replace(/^TeensyTLS_/, '');
}

const label = option('--label', null) ?? describe();
if (!/^[\w.+-]+$/.test(label)) throw new Error(`--label ${label}: letters, digits and . _ + - only`);
const stage = path.join(out, `TeensyTLS_${label}`);
const zip = `${stage}.zip`;
fs.rmSync(stage, { recursive: true, force: true });
fs.rmSync(zip, { force: true });

run(process.execPath, ['tools/build-firmware.mjs', '--target', 'tr-plus', '--host-sketch', 'Source/Teensy/TeensyTLS',
  '--host-tls', '--out', out, '--force', ...(flag('--ccache') ? ['--ccache'] : [])]);
const trh = fs.readdirSync(out).filter((name) => name.endsWith('_TeensyTLS.TRH'))
  .map((name) => path.join(out, name)).sort((a, b) => fs.statSync(b).mtimeMs - fs.statSync(a).mtimeMs)[0];
if (!trh) throw new Error(`no *_TeensyTLS.TRH in ${out}`);

const packageOut = path.join(out, 'package');
fs.rmSync(packageOut, { recursive: true, force: true });
run(process.execPath, ['tools/build-extension.mjs', '--id', 'WWW', '--extensions', 'www,tls', '--services', '0',
  '--source', 'vm/hello/hello.cpp', '--client-source', 'Source/C64/TeensyTLS/webget.a', '--out', packageOut]);

fs.mkdirSync(path.join(stage, 'VMS'), { recursive: true });
fs.cpSync(path.join(packageOut, 'VMS', 'WWW'), path.join(stage, 'VMS', 'WWW'), { recursive: true });
fs.copyFileSync(path.join(hostDir, 'ca.pem'), path.join(stage, 'VMS', 'WWW', 'ca.pem'));
fs.copyFileSync(trh, path.join(stage, path.basename(trh)));
fs.writeFileSync(path.join(stage, 'TeensyTLS Downloader.www'), '');
fs.writeFileSync(path.join(stage, 'basic.tls'), '');
for (const [source, name] of [['tlsterm', 'TeensyTLS Terminal'], ['browse', 'TeensyTLS Web Browser']]) {
  run('acme', ['-f', 'cbm', '-o', path.join(stage, `${name}.tls`), path.join(root, 'Source', 'C64', 'TeensyTLS', `${source}.a`)]);
}
fs.cpSync(path.join(root, 'Source', 'C64', 'TeensyTLS', 'html'), path.join(stage, 'TeensyTLS', 'html'), { recursive: true });
fs.copyFileSync(path.join(hostDir, 'README.txt'), path.join(stage, 'README.txt'));

// Entries are stored relative to the stage, so the zip unpacks onto a card root as is.
const zipped = spawnSync('zip', ['-r', '-X', '-q', zip, '.'], { cwd: stage, stdio: 'inherit' });
if (zipped.status !== 0) throw new Error(`zip failed (${zipped.error ?? `exit ${zipped.status}`})`);

console.log(`\nTeensyTLS ${label}:\n  ${path.relative(root, stage)}/\n  ${path.relative(root, zip)}`);
