// SPDX-License-Identifier: MIT
// The shared D64/D71/D81 engine (Source/Teensy/DiskImage), built with the firmware's warnings as C and as C++.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');
const HARNESS_SOURCE = path.join(FIRMWARE_ROOT, 'tests/disk_image_harness.c');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const missingTool = ['cc', 'c++'].find((tool) => !commandExists(tool));
const skip = missingTool && !inCi && `${missingTool} is not on PATH`;

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  assert.equal(missingTool, undefined, 'CI installs every tool this test needs, so it must not skip there');
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'disk-image-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('cc', ['-std=c99', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const asCpp = spawnSync('c++', ['-x', 'c++', '-std=gnu++17', '-Wall', '-Werror', '-fsyntax-only', HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(asCpp.status, 0, `the firmware compiles this as C++: ${asCpp.stderr}`);
  return harnessPath;
}

const runHarness = (...args) => {
  const ran = spawnSync(harness(), args, { encoding: 'utf8', timeout: 60000 });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.trim();
};

// 1541 DOS order: a file starts on the track next to the directory (18, or 40 on a 1581), at sector 0
const NEW_DISKS = {
  d64: 'free=664,661 blocks=3 first=17/0 same=1',
  d71: 'free=1328,1325 blocks=3 first=17/0 same=1',
  d81: 'free=3160,3157 blocks=3 first=39/0 same=1',
};

for (const [kind, expected] of Object.entries(NEW_DISKS)) {
  test(`${kind}: a file saved on a blank disk reads back, and takes its blocks from the free count`, { skip }, () => {
    assert.equal(runHarness('new', kind), expected);
  });
}

test('the image kind follows the file size, error bytes and 40-track D64s included', { skip }, () => {
  const sizes = {
    174847: 'none',
    174848: 'd64 35',
    175531: 'd64 35',
    196608: 'd64 40',
    197376: 'd64 40',
    349696: 'd71 70',
    351062: 'd71 70',
    819200: 'd81 80',
    822400: 'd81 80',
  };
  for (const [size, expected] of Object.entries(sizes)) assert.equal(runHarness('size', size), expected, `${size} bytes`);
});

test('a file grows into tracks before its last one in the allocation order once a scratch frees them', { skip }, () => {
  assert.equal(runHarness('wrap'), 'append=0 write=600 close=0 same=1');
});

// The first write of the close is the last data sector, the second the directory entry
for (const how of ['new', 'append', 'copy']) {
  for (const nth of [1, 2]) {
    test(`${how}: a close whose write ${nth} fails leaves the disk as it was before the write began`, { skip }, () => {
      assert.equal(runHarness('closefail', how, String(nth)), 'close=-1 free=662,662 files=1 old=2,1');
    });
  }
}

test('"@:" replaces a file once the new one is written, freeing the old blocks', { skip }, () => {
  assert.equal(runHarness('replace', 'fit'), 'create=0 write=5080 close=0 free=654,644 files=1 data=new');
});

test('"@:" with room for the new file only after the old one is freed fails, and keeps the old file', { skip }, () => {
  assert.equal(runHarness('replace', 'full'), 'create=0 write=-3 close=0 free=15,15 files=1 data=old');
});

test('"@:" over a locked file refuses before writing anything', { skip }, () => {
  assert.equal(runHarness('replace', 'locked'), 'create=-7 write=0 close=0 free=654,654 files=1 data=old');
});

test('a directory listing tells a small buffer apart from an image it cannot read', { skip }, () => {
  const results = { fits: 'dir=ok', small: 'dir=-12', unreadable: 'dir=-1', loop: 'dir=-2' };
  for (const [how, expected] of Object.entries(results)) assert.equal(runHarness('dir', how), expected, how);
});

test('scratching a file with a block on tracks 36-40 of a 40-track D64 frees the rest and drops the entry', { skip }, () => {
  assert.equal(runHarness('scratch40'), 'scratch=1 files=0 free=662,664');
});

// After a failed write the file is gone; a write or close on that handle must not bring it back
for (const how of ['new', 'replace']) {
  test(`${how}: a write and a close after a failed write refuse, and leave the disk as it was`, { skip }, () => {
    assert.equal(runHarness('writefail', how), 'write=-3 again=-1 close=-1 free=15,15 files=1 data=old');
  });
}

test('a close after a failed write leaves alone a file saved since into the blocks it freed', { skip }, () => {
  assert.equal(runHarness('writefail', 'reuse'), 'write=-3 again=-1 close=-1 free=15,0 files=2 data=old other=new');
});

test('the exact open takes only those sizes, and nothing between them', { skip }, () => {
  const sizes = {
    174848: 'd64 35',
    175531: 'd64 35',
    175532: 'none',
    180000: 'none',
    196608: 'd64 40',
    197376: 'd64 40',
    349696: 'd71 70',
    351062: 'd71 70',
    819200: 'd81 80',
    819201: 'none',
    822400: 'd81 80',
    1000000: 'none',
  };
  for (const [size, expected] of Object.entries(sizes)) assert.equal(runHarness('exact', size), expected, `${size} bytes`);
});

// Each write of the operation fails in turn
for (const [kind, scratches] of [['d64', 4], ['dnp', 7]]) {
  test(`${kind}: a full directory whose growing fails keeps its files, and loses no block`, { skip }, () => {
    assert.equal(runHarness('growfail', kind), 'failed=7 lost=0 broken=0');
  });
  test(`${kind}: a scratch that fails partway leaves no entry whose blocks are free`, { skip }, () => {
    assert.equal(runHarness('scratchfail', kind), `failed=${scratches} crossed=0`);
  });
}

for (const kind of ['d64', 'd71', 'd81', 'dnp']) {
  test(`${kind}: validate keeps the info blocks and VLIR records of GEOS files, those on the border sector included, and nothing for a file that is no GEOS file`, { skip }, () => {
    assert.equal(runHarness('validategeos', kind), 'validate=0 bam=1 record=-1,1 others=0,1 offdisk=0,1');
  });
}

for (const kind of ['d64', 'd81', 'dnp']) {
  test(`${kind}: validate stops at a sector it cannot read and changes nothing, but a link off the disk only ends its file`, { skip }, () => {
    assert.equal(runHarness('validateread', kind), 'first=-1,1 third=-1,1 marked=-11,1 link=0 side=-1,1');
  });
}

// A 1581 partition is a run of sectors whose first bytes are the partition's own data, not links
const PARTITION = [
  ['validate keeps all its sectors', 'validate', 'validate=0 free=3037,3037 run=120 file=1 files=2'],
  ['scratch frees its sectors and no others', 'scratch', 'scratch=1 free=3037,3157 run=0 file=1 files=1'],
  ['scratch stays on the disk and off the directory track, whatever the entry says', 'wild',
    'wild=1 free=-4,3037 run=120 file=1 files=1'],
  ['"@:" over it frees its sectors and no others', 'replace', 'replace=0 free=3037,3156 run=0 file=1 files=2'],
  ['append refuses it as no file', 'append', 'append=-9 free=3037,3037 run=120 file=1 files=2'],
  ['copy refuses it as no file', 'copy', 'copy=-9 free=3037,3037 run=120 file=1 files=2'],
];

for (const [what, op, expected] of PARTITION) {
  test(`d81 partition: ${what}`, { skip }, () => {
    assert.equal(runHarness('partition', op), expected);
  });
}

test('dnp: a 255-track partition has its sectors counted', { skip }, () => {
  assert.equal(runHarness('dnp', 'sectors'), 'sectors=65280');
});

// The partition these start from is laid out by hand as VICE's format leaves one, so the engine's format is checked too
const DNP = [
  ['a block is one bit of the BAM, first sector in the top bit, and a taken one names the next free', 'blocks',
    'alloc=0,0 bits=7f,bf free=2496,2494 taken=-4,1/65 freed=0,0 bits=ff,ff'],
  ['a file runs on from the last track to 1/64 and up, and never into 1/35-1/63', 'wrap',
    'first=3/255 next=1/70 same=1 full=-3 free=0 allocatable=0'],
  ['a full directory takes a sector, and a sub-directory\'s entry counts it', 'grow',
    'room=0 root=1/35 sub=1/65->1/83 check=0 files=9 type=86 blocks=3 files=9'],
  ['a directory of 254 full sectors takes no more', 'limit', 'room=-3 create=-3 files=2032 same=1'],
  ['a broken directory is refused, and growing one leaves an entry that is not its own alone', 'badlinks',
    'free=-13 bam=-2 loop=-2 none=-8 parent=2,2 files=9'],
  ['a pattern for scratch or copy passes over a directory', 'patterns', 'copy=0,1 scratch=2 left=SUB,1 entry=-9 used=2'],
  ['a format gives the partition VICE\'s does, and goes back to the root', 'format', 'quick=1 full=1 root=1'],
  ['validate rebuilds the BAM through all directories and deletes an unclosed file', 'validate',
    'validate=1 bam=1 in-use=10 deep=1 root=2'],
  ['validate refuses directories and chains that loop, and leaves the BAM alone', 'badtree', 'self=-2,1 remove=-14 loop=-2,1'],
  ['directories are made and removed, but not one that is locked or holds a file', 'dirs',
    'make=0,-4,-5 two=TWO,TR,1H up=1,1 empty=0 gone=-8 full=-14 locked=-7 removed=0 used=0 files=0'],
  ['a directory whose making fails at any write leaves no entry and no lost block', 'dirfail', 'failed=5 lost=0 left=0'],
];

for (const [what, op, expected] of DNP) {
  test(`dnp: ${what}`, { skip }, () => {
    assert.equal(runHarness('dnp', op), expected);
  });
}
