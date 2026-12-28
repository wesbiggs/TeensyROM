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
| `spirorotate3reu.asm` | `spirorotate3` drawn once a loop into an REU, then played back from it |
| `spiro_defs.a`, `spiro_core.a`, `spiro_anim.a` | shared code |

## spirorotate3reu

Each pass draws its frames once, stashing each into the REU, until the picture is back where it
started, then plays the stored frames round by REU transfer for 15 seconds. The loop is worked out
from the designs rather than by comparing frames: a design with ring R and wheel S has
R / gcd(R, S) points, so the three together repeat every 360 / g degrees, g the gcd of their point
counts, and turning d degrees a frame the loop is 360 / gcd(360, d * g) frames. (A design turned by
one of its own periods lands its points between the old ones, so the frames differ by a few pixels
and would not compare equal.) A frame stores the 32 columns from column 4, the only ones a design
reaches: 6400 bytes, 25 transfers of 256.

Where the REU cannot hold the loop (81 frames in 512K, 20 in 128K), the pass picks designs whose
point counts share a factor that makes the loop fit: at a degree a frame in 512K, all a multiple of
5, a 72-frame loop. Keys: + and - change the turn and start a new pass, Q stops and prints the
build and playback rates.

Run it with an REU: on the TR+, Multi IO with the REU (j) for the 6510, or with the REU, TDrive
KERNAL and TeensyCPU (t) for TeensyCPU (`../README.md`, How it runs the C64). `-DTEST=1` runs two passes without keys and writes the
figures to `$0340` for `spirorotate3reu.test.mjs`; `-DNOSYNC=1` shows each played frame without
waiting for the bottom of the screen, to time the transfers alone.

Measured in emulation only, not on hardware:

| Where | Build | Playback | Playback, `NOSYNC` |
|---|---|---|---|
| VICE x64sc, PAL 6510, 512K REU | 0.09-0.14 frames/s | 50.0 frames/s | 107 frames/s |
| `emu_teensycpu --speed 100 --reu 512` | 12.5 frames/s | 50.0 frames/s | 153 frames/s |

The host model leaves out the video flush, so its unsynced figure is the 6502's side alone; on the
TR+ each played frame also goes to the C64 in a flush. Each run picks its own designs, so the build
rates vary from run to run.
