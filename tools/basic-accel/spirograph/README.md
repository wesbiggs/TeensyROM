# Spirograph demos

Machine code spirographs for timing TeensyCPU against the C64's own 6510. Each builds with ACME:

```bash
cd tools/basic-accel/spirograph
acme -f cbm -o spirorotate3.prg spirorotate3.asm
```

| File | What it draws |
|---|---|
| `spirograph.bas`, `spirograph2.bas`, `spirograph3.bas` | the BASIC versions |
| `spirograph2.asm` | hi-res designs, one at a time |
| `spirograph3.asm` | multicolor designs, three at a time |
| `spirorotate2.asm` | hi-res designs turning, double-buffered |
| `spirorotate3.asm` | three multicolor designs turning together, double-buffered |
| `spirorotate3reu.asm` | `spirorotate3` drawn once a loop into an REU and played back from it, the next pass drawn during playback |
| `spiro_defs.a`, `spiro_core.a`, `spiro_anim.a` | shared code |

## spirorotate3reu

Each pass draws its frames once, stashing each into the REU, until the picture is back where it
started, then plays the stored frames round by REU transfer for at least 15 seconds. While they
play, the next pass is drawn and stashed: the drawing hands over to the playback every two points,
which fetches the next frame into the hidden buffer and shows it from line 251. On a 6510 a fetch
is about a third of a frame, so drawing goes on in the rest.

The loop is worked out from the designs rather than by comparing frames: a design with ring R and
wheel S has R / gcd(R, S) points, so the three together repeat every 360 / g degrees, g the gcd of
their point counts, and turning d degrees a frame the loop is 360 / gcd(360, d * g) frames. (A
design turned by one of its own periods lands its points between the old ones, so the frames differ
by a few pixels and would not compare equal.) A frame stores the 32 columns from column 4, the only
ones a design reaches: 6400 bytes, 25 transfers of 256.

The REU is a ring of frame slots from page 1, as many as its size holds (the program probes it):
20 in 128K, 81 in 512K, 2621 in 16M. Each pass's frames follow the last pass's. The next pass is
stored only in the slots the playing pass leaves; when they run out, it waits for the playing pass's
time to end, then draws the rest on screen, each frame shown as it is stored, as the first pass is.
Otherwise the playing pass keeps playing until the next is ready. Where the REU cannot hold one
loop, the pass picks designs whose point counts share a factor that makes it fit: at a degree a
frame in 512K, all a multiple of 5, a 72-frame loop.

The next pass is drawn into a third bitmap, in the RAM under BASIC at `$A000`, so the program runs
with BASIC switched out, and the part of the program past `$2000` is copied to `$4800` at the start.
Keys: + and - change the turn and start the next pass again at the new turn, another key ends the
playing pass once the next is ready, and Q stops and prints the build and playback rates.

Run it with an REU: on the TR+, Multi IO with the REU (j) for the 6510, or with the REU, TDrive
KERNAL and TeensyCPU (t) for TeensyCPU (`../README.md`, How it runs the C64). `-DTEST=1` runs two
passes without keys and writes the figures to `$0340` for `spirorotate3reu.test.mjs`; with it,
`-DVERIFY=1` checks each played frame against a checksum of the frame stored in its slot (too slow
for a 6510's playback, so for the host model). `-DNOSYNC=1` shows each played frame without
waiting for the bottom of the screen, to time the transfers alone.

Measured in emulation only, not on hardware, two passes each. The build rate counts every frame
stored, the first pass's on screen and the next one's during playback, over the time each pass took
to store; the playback rate is while the next pass is drawn:

| Where | Build | Playback |
|---|---|---|
| VICE x64sc, PAL 6510, 512K REU | 0.08-0.09 frames/s | 49.7 frames/s |
| `emu_teensycpu --speed 100 --reu 512` to `16384` | 5-9 frames/s | 50.2-50.6 frames/s |

Stored during playback, a pass goes at about two thirds of the on-screen rate: on a 6510, several
minutes for a 40-frame loop; under TeensyCPU, under ten seconds. The jiffy clock runs at 60 Hz, so a
playback rate a little over 50 in the host model is its timing, not extra frames. The host model
leaves out the video flush, which on the TR+ also sends each played frame to the C64. Each run
picks its own designs, so the build rates vary from run to run.
