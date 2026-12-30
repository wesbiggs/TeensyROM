# TeensyCPU

TeensyCPU is an experimental Special IO for the TR+ (`IOH_TeensyCPU.c`). It runs the C64's CPU
work on the Teensy: from boot, BASIC, the TDrive KERNAL and the programs they load run on an
emulated 6502 in the Teensy, against a copy of the C64's RAM. The C64's own 6510 is parked, and
its chips (the VIC, the SID, the CIAs, color RAM) are reached by DMA. It accelerates the C64 in
two ways:

- **Raw 6510 acceleration.** A fast 6502 core (`Cpu6502.h`), with a run cache that decodes code
  once and runs it again without fetching or decoding, runs any machine code, BASIC's
  interpreter and the KERNAL included, many times faster than the 6510.
- **A BASIC accelerator.** BASIC's slowest routines are answered in C instead of emulated: the
  float arithmetic and the math functions (`CbmFloat.h`), and the interpreter's own hot loops
  (variable lookup, array indexing, CHRGET). Each answer leaves memory, registers, flags and the
  cycle count as the ROM would, bit for bit.

On the Rugg/Feldman BASIC benchmarks it runs 100 to 450 times as fast as the C64
([Results](#results)).

| File | What it is |
|---|---|
| `Source/Teensy/MinimalBoot/Common/IO_Handlers/IOH_TeensyCPU.c` | the Special IO: boot, the bus, the jiffy IRQ, the video flush, the run loop |
| `Source/Teensy/BasicAccel/TeensyCPU.h` | TDrive's mailbox and window answered from C, and the traps at BASIC's main loop |
| `Source/Teensy/BasicAccel/BasicEmu.h` | the C64 around the core: the RAM copy, banking, the bus, the hooks |
| `Source/Teensy/BasicAccel/Cpu6502.h` | the 6502 core and its run cache |
| `Source/Teensy/BasicAccel/CbmFloat.h` | BASIC's float routines in C, bit-exact with the ROM |
| `tools/basic-accel/emu_teensycpu.c` | TeensyCPU on the host, against a model of the C64 |
| `tools/basic-accel/emu-model.mjs`, `emu_model.c` | runs a listing on `BasicEmu.h` against a model of the C64, and times it |
| `Source/Teensy/BasicAccel/EmuBench.h` | that model of the C64's chips, for the host and for the board benchmark |
| `tools/basic-accel/basic-tokenize.mjs` | a listing to a `.prg`, as the C64 crunches it |

## Using it

Set the Special IO to **TeensyCPU** (TR+ only), then launch a program from the TR menu or exit to
BASIC. The launch is TDrive's: the TDrive KERNAL is patched in and the drive set up, and the menu
copies the character ROM to `$C000`, which DMA cannot read from the ROM itself. The Teensy then
boots the BASIC ROM and the TDrive KERNAL on its 6502. At the first `READY.` a launched program
is put back at `$0801` and `RUN` typed.

LOAD and SAVE on TDrive's devices are answered in C (`TeensyCPU.h`), so a program loads from the
BASIC prompt without leaving the emulator. The TR menu button, or a `SYS 64738`, goes back to the
TR menu, as it does from TDrive.

## How it runs the C64

- **The 6510 is parked.** Once the emulator boots, an NMI sends the 6510 through the KERNAL's
  `$FE43` to a `JMP` loop at `$1FF0`, which reads nothing but itself. Each DMA transfer takes the
  bus for itself only, on the next cycle. (A C64 held by DMA for seconds runs RAM accesses on an
  address bus nobody drives, and on a breadbin C64 and a C128 that rewrote one DRAM row's cells.
  The VIC never sees `$1000-$1FFF`, so the video flush never writes the loop.)
- **RAM is a copy.** The 6502 reads and writes it at the Teensy's speed. A dirty bitmap marks
  what it writes, and every 20 ms the bytes the VIC displays go to the C64: the screen, the
  character set or bitmap, and the enabled sprites, by the `$DD00`, `$D018`, `$D011` and `$D015`
  values last written. RAM under I/O (`$D000-$DFFF`) is never flushed: the parked 6510's port maps
  I/O there, so a DMA write would reach the chip instead.
- **I/O goes to the bus** (`$D000-$DFFF` while the emulated port maps it in), one DMA access for
  each the 6502 makes. A read-modify-write on I/O writes the old value first, as the NMOS part
  does (`INC $D019` relies on it). TDrive's mailbox (`$DE0A-$DE11`), Multi IO's descriptor (`$DF38-$DF3D`) and window (`$DF80-$DFFF`)
  are answered from C; nothing else answers IO1 or IO2.
- **The 6510's port** (`$00/$01`) is inside the CPU, where DMA cannot reach, so the banking is
  modeled.
- **The jiffy IRQ** is timed on the Teensy from CIA1 timer A's latch, at the measured bus clock:
  the real CIA counts too, but its IRQ line reaches only the parked 6510. A read of `$DC0D`
  clears the real flag and the emulated one. The KERNAL's IRQ runs on the 6502, keyboard scan
  included.
- **It runs from `loop()`,** in 1 ms slices, so USB, TCP and the drive's write-back keep running.
  While the 6502 has I set, a slice runs on up to 20 ms, so code timed against a CIA or the raster
  is not split by the main loop's pass. `isrPHI2` is masked during a slice: it runs every bus
  cycle, and with nothing to answer it took 41% of the Teensy's CPU. It is unmasked for each
  transfer and between slices.

While it runs, the remote protocol's WriteC64Mem, WriteC64Spans and ReadC64Mem
([ControlComms.md](../../docs/ControlComms.md)) reach the emulator's RAM, not the C64's: DMA to
the C64 would land under the emulator's copy, which the next flush writes back over it. So a host
that types into the keyboard buffer (`$0277` and `$C6`) is read by the emulated KERNAL. Reads see
ROM and RAM as the emulated `$01` maps them, as DMA sees the C64's; `$D000-$DFFF`, where that maps
I/O in, still reaches the C64's chips. WriteC64Spans's LockToStore is refused: the store it waits
for is the emulated 6502's, which no bus snoop sees.

A command of 100 ms or more (from the line typed to the next `READY.`) prints a profile to USB
serial: the speed against a C64, and how the time split between emulation, hooks, flushes and DMA,
with the calls and time of each hook. Its last lines sample the 6502's PC every 2048 emulated
cycles or so, leaving out the cycles the hooks answered, and list each PC with 0.1% of the samples
or more: the ROMs by 4 bytes, RAM by page. `pc-profile.mjs` names them by the routines in VICE's
symbol file and sums them by routine:

```bash
node tools/basic-accel/pc-profile.mjs serial.log
```

## Raw 6510 acceleration: the core and the run cache

`Cpu6502.h` runs the 151 documented opcodes, and the undocumented ones whose NMOS behavior is
known (as VICE models it), and counts the cycles each would take on the real part. It stops at a
JAM, and at ANE (`$8B`) and LXA (`$AB`), whose result differs from one chip to the next; it makes
none of the real part's dummy reads. It keeps N and Z as the last result and its state in
registers, and its hot path is in ITCM.

Code the 6502 runs again and again is decoded once into blocks (`CPU6502_RUN_CACHE`): a straight
run of up to 39 instructions, through JMP and JSR and past the branches not taken, which
`Cpu6502Run` then steps through without fetching, decoding or checking for an interrupt before
each instruction. A write onto decoded code, a change of the banking, or a trap patched into the
ROM copy drops what it affects. Each instruction still checks the run's budget, so a run stops
where it would without the cache; an IRQ that rises inside a block is taken at its end. It pays
off most on machine code, whose straight runs are longer than BASIC's. The cache, about 200 KB,
is in RAM2 for as long as the emulator runs.

`cpu6502.test.js` checks every documented opcode against `tools/lib/mos6502.mjs`: registers,
flags, cycles and every write, from random states steered onto page crossings, wraps and
interrupts. The undocumented ones are checked the same way against a reference built from
`mos6502.mjs`'s documented halves (SLO is ASL then ORA) and VICE's ARR, SBX and SHA/SHX/SHY/TAS.
`cpu6502-cache.test.js` runs random programs that rewrite themselves and switch banks, with and
without the cache, and checks that every register, count and byte matches. `basic-emu.test.js`
checks the banking, the bus, the hooks and the flush on made-up ROMs.

## The BASIC accelerator

`BasicEmuInit` puts a JAM in the copy of the ROM at each entry below. The 6502 stops there and
calls the C routine with its real registers. If the routine declines (where the ROM would raise an
error, or a case it does not cover), the instruction the JAM covered runs and the ROM carries on.
A program that PEEKs a patched ROM byte reads the JAM.

| Routine | Hooked at | What it does |
|---|---|---|
| FADDT, FSUBT, FMULTT, FDIVT | `$B86A`, `$B853`, `$BA2B`, `$BB12` | ARG + − × ÷ FAC: the operators, and the ROM's math on its way |
| FADD, FSUB, FMULT, FDIV | `$B867`, `$B850`, `$BA28`, `$BB0F` | the same, with ARG first unpacked from the address in A/Y (CONUPK folded in) |
| FIN | `$BCF3` | parses the number at TXTPTR: program text, INPUT, READ, VAL |
| QINT, AYINT | `$BC9B`, `$B1BF` | FAC to an integer: INT, POKE and PEEK addresses, AND, OR, NOT, integer variables and indexes |
| POLY1, POLY2, LOG, SIN, COS | `$E043`, `$E059`, `$B9EA`, `$E26B`, `$E264` | the series and functions, answered whole |
| PTRGET | `$B08B` | reads a variable's name and finds it; a new variable or an array goes on in the ROM |
| VarSearch | `$B0E7` | the search of the variables, for the names PTRGET leaves to the ROM |
| AryScan, UMULT | `$B218`, `$B355` | the search of the arrays, and the index multiply |
| MOVFM, MOVMF | `$BBA2`, `$BBD4` | copy a float between FAC and memory |
| CHRGET | at each JSR or JMP to it from the BASIC ROM | reads the next character of program text, while `$0073-$008A` hold the KERNAL's copy of it |

PTRGET and the search it leaves to the ROM remember each variable they find, so the next search
for it skips the walk through the variables before it. What they remember holds while VARTAB and
ARYTAB stay where they were and no name the walk read is written: those bytes are marked in the
run cache's bitmap of decoded code, whose check on every write flushes the run cache, and the
remembered variables with it. `hook_equiv.c` runs searches in one session, with writes to values,
names and the tables between them, against the same search with nothing remembered.

The float ports hand back to the ROM only where the ROM would raise an error: `?OVERFLOW ERROR`,
`?DIVISION BY ZERO ERROR` or (AYINT) `?ILLEGAL QUANTITY ERROR`.

### Bit-exact includes the ROM's quirks

The ports follow the ROM instruction by instruction, flags included. The one exception is
FMULTT's shift-and-add loop, which is computed as five multiplies. Two of the ROM's quirks
matter:

- **MULSHF's extra signed shift.** If MULSHF (`$B983`) is entered with carry clear, it shifts
  the partial product an extra bit right, as a signed value. In FMULTT that happens for a
  second zero multiplier byte in a row. Leaving it out changes 17% of random products.
- **Fills from `$68`.** An add that shifts an operand by whole bytes fills them from `$68`,
  not with zeros.

The operand entries can be handed an operand in zero page, in BASIC's temporaries or in FAC or ARG
themselves, and CONUPK then reads some bytes it has just written; the port does the same. AYINT's
range check is an FCOMP against its constant at `$B1A5`, so FCOMP is ported too.

`cbm-float.test.js` runs 10,000 cases per routine against the ROM and compares every zero-page
byte, register and flag; `cbm-float-vectors.txt` holds the ROM's results for 20,000 more per
routine, so CI checks them without the ROM. FIN's cases are number-like text: signs, spaces,
points, exponents signed by characters or by the `+`/`-` tokens, over-long exponents, and
assorted terminators. `float-cases.mjs` makes the cases and runs the ROM routines in
`mos6502.mjs`; `gen-float-vectors.mjs` rewrites the vectors file. `hook_equiv.c` runs the
interpreter hooks (PTRGET, the searches, UMULT, MOVFM, MOVMF, CHRGET) against the ROM on random
variable tables and text, and `emu-model.test.mjs` checks that the sine plot draws the same bitmap
with every hook as with none.

## cc65's runtime

Programs built with cc65 spend much of their time in its runtime library. A long (32-bit) value
lives in A, X and the zero-page pair `sreg`, and the compiler pushes, loads, stores and combines
longs through routines like `pusheax` and `tosaddeax`, each 10 to 30 instructions on the C
stack at `sp`. In c64-bitcoin-miner's demo about 45% of the 6502's time went to them.

`Cc65Rt.h` answers eleven of them in C: `decsp4`, `pusheax`, `ldeaxysp`, `ldeaxi`,
`steaxysp`, `addysp1`, `addysp` and `tosaddeax`, `tosandeax`, `tosoreax`, `tosxoreax`.
Nothing is set up per program, since each program links the runtime at its own addresses and
cc65 versions move its zero page. As the run cache decodes a JSR or JMP, `Cc65RtAt` reads the
bytes at its target; a routine it knows by them, with the zero page its bytes name, becomes a
hook, and the block holds the call as one step (`Cpu6502U_Hook`, with `CPU6502_HOOKS`) and goes
on at the return address. The routine's bytes are marked as decoded code, so a program loaded
over it flushes the run cache and the hooks with it, and a hook whose page the banking has
changed since runs the bytes now there.

Each port does what the routine does, the bytes it leaves on the stack page and its dirty bits
included, and counts the cycles the routine takes, page crossings and branches too, so a speed
set at `$D031` stays exact for cc65 programs. A port leaves the routine to the 6502 in decimal
mode, where the routine adds or subtracts, and where the long it reads or writes is in I/O, the
zero page or the stack page. `cc65_equiv.c` (`cc65-hooks.test.mjs`) lays the routines out at
random addresses with a random zero page and runs random states through each, natively and
hooked, comparing the registers, the cycles, all 64K and the dirty bits; then a routine written
over, and one BASIC's ROM is banked over.

On the host model the miner's demo reaches its winning nonce in the same cycle count, with the
same RAM, with 42% fewer 6502 instructions: about 10 million calls at 16 instructions each.
It runs about 1.25 to 1.35 times as fast there.

On the TR+ the ports and the run cache's decoder (`CC65_RT_FN`, `CC65_RT_FIND_FN`,
`CPU6502_DECODE_FN`) are in ITCM. The ports' 5 KB took a ninth 32 KB bank, which this branch pays
for by cutting the main image's RAM1 file buffer to 72 KB (`MaxRAM_ImageSize`, as the personal
all-in build does): that leaves 35.5 KB of stack. Wes's runs of the jiffy-printing build of the
miner's demo on his NTSC C64, at maximum speed:

| Build | Jiffies | Each cc65 call | Each block decoded |
|---|---|---|---|
| Before the hooks (the README's earlier run) | 2734 | | |
| Same base, hooks off (`firmware/teensycpu-cc65-off`, 5a80a549) | 2773 | | |
| Ports in flash | 3733 | about 1.5 µs | 2.7 µs |
| Ports in ITCM | 2505 | 295 ns | 2.7 µs |
| Ports and decoder in ITCM | 2475 | 295 ns | 2.6 µs |

So 67× the C64 against VICE's 167952 jiffies, up from 61× with the hooks off: the hooks cut the
miner's time by about 11%. Wes judged that too small a gain, for cc65 programs only, to justify the
code and the ITCM it takes, so this branch is kept as a record and the hooks are not carried forward. The run of 2475 spent 3.8 s of its 41 s
in the ports and 6.2 s decoding 2.4 million blocks: the miner's code does not fit the run cache,
which fills and starts over about 2,400 times. On the host, doubling `CPU6502_CACHE_UOPS` cut its
decodes 42%, at 128 KB more of RAM2 than TeensyCPU's state, about 340 KB of the 506 KB, already
takes. A command's profile on USB serial lists the calls and declines of each routine, the time in
the ports, and the run cache's decodes, their time and its flushes.

## Results

The Rugg/Feldman benchmarks (`benchmarks/`) on an NTSC breadbin C64, loaded with TDrive at the
BASIC prompt, in TI jiffies; each listing's last line is `PRINT TI:END`. Native is the same
listing on the same C64 at the stock BASIC prompt.

| | Native | TeensyCPU | Speedup |
|---|---|---|---|
| BM1 | 79 | 1 | 40× or more |
| BM2 | 555 | 5 | 111× |
| BM3 | 1048 | 9 | 116× |
| BM4 | 1157 | 9 | 129× |
| BM5 | 1249 | 10 | 125× |
| BM6 | 1861 | 17 | 109× |
| BM7 | 2941 | 29 | 101× |
| BM8 | 6773 | 15 | 452× |

A one-jiffy timer makes the short runs coarse: BM1 is 1 jiffy give or take one, and BM2's 5 could
be 4 or 6. BM8 is nearly all float work, which the BASIC accelerator answers; the others are
mostly the interpreter, which the core and the interpreter hooks speed up. The first version took
2, 10, 20, 19, 22, 36, 60 and 43 jiffies, at about 81 ARM cycles a 6502 instruction.

`benchmarks/rugg-feldman-1.bas` to `-8.bas` are the eight benchmarks Tom Rugg and Phil Feldman
published in Kilobaud in 1977. Each adds to the one before: an empty FOR loop, then an IF loop,
arithmetic, constants, a GOSUB, an inner FOR loop, an array store, and last `^`, LOG and SIN. The
listings here were written from the published ones without a copy at hand, and are not yet checked
against the article. For the host model, line 90 zeroes TI through `TI$` and the last line stores
TI at 830-831 and 1 at 828 in place of `END`.

`benchmarks/rugg-feldman-all.bas` runs the eight in one program, for one figure over the whole
mix. Each starts after a `CLR`, so its variables are created in the same order as in its own
listing, and its jiffies go to 832 + 2 × (n − 1). A `GOTO` or `GOSUB` back to an earlier line
searches from the start of the program, so each benchmark after the first also steps over the
lines before it, and runs slower than its own listing. Where `$D031` reads as anything but 255
(an Ultimate's or TeensyCPU's turbo register; the VIC's unused registers read 255), it runs the
eight at each of the 16 speeds, 1x first (on TeensyCPU, the 6510 itself), then at TeensyCPU's
64 to 192x and at maximum (`POKE 53297,127`), keeping each round's times at $C008, and prints a line for each speed as its round ends:
`1x: 79 581 ... 7010, total 16507`. Otherwise it runs them once, as `1x`. The first round's
total also goes to 830-831 for the host model. After each change of speed it counts to 50 before
the next round, so TeensyCPU has taken the program from the 6510 when the clock starts.

The baseline below, from VICE's x64sc, was taken with an earlier version of the listing, which
printed a line before and after each benchmark and had no speed loop, so it differs a little from
the `1x` line the listing prints now:

| | BM1 | BM2 | BM3 | BM4 | BM5 | BM6 | BM7 | BM8 | Total |
|---|---|---|---|---|---|---|---|---|---|
| NTSC | 79 | 581 | 1097 | 1239 | 1333 | 2007 | 3141 | 7010 | 16507 |
| PAL | 81 | 598 | 1128 | 1275 | 1393 | 2067 | 3233 | 7216 | 16991 |

On the same NTSC breadbin under TeensyCPU it took 107 jiffies in all: 154× VICE's NTSC run.

The listing's speed loop on a TR+ in an NTSC C64 (December 24, 2026, `firmware/teensycpu-turbo`, badline
timing on), in jiffies. Speedup is the 1x total over each speed's; 1x runs on the 6510 itself.
Each selected speed comes within 2% of its multiple, a little over it, and maximum is about 158
times the C64:

| Speed | BM1 | BM2 | BM3 | BM4 | BM5 | BM6 | BM7 | BM8 | Total | Speedup |
|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| 1x | 78 | 573 | 1082 | 1216 | 1321 | 1967 | 3092 | 6959 | 16288 | 1.0x |
| 2x | 38 | 283 | 535 | 600 | 653 | 973 | 1529 | 3440 | 8051 | 2.0x |
| 3x | 26 | 188 | 355 | 399 | 434 | 647 | 1017 | 2288 | 5354 | 3.0x |
| 4x | 20 | 141 | 267 | 300 | 325 | 484 | 761 | 1714 | 4012 | 4.1x |
| 5x | 16 | 113 | 213 | 239 | 260 | 387 | 609 | 1370 | 3207 | 5.1x |
| 6x | 13 | 94 | 177 | 200 | 216 | 322 | 507 | 1142 | 2671 | 6.1x |
| 8x | 9 | 70 | 133 | 150 | 163 | 242 | 380 | 856 | 2003 | 8.1x |
| 10x | 8 | 56 | 107 | 119 | 130 | 193 | 304 | 685 | 1602 | 10.2x |
| 12x | 7 | 47 | 88 | 100 | 108 | 161 | 253 | 570 | 1334 | 12.2x |
| 14x | 6 | 40 | 76 | 86 | 93 | 138 | 217 | 489 | 1145 | 14.2x |
| 16x | 4 | 35 | 66 | 75 | 81 | 121 | 190 | 428 | 1000 | 16.3x |
| 20x | 4 | 28 | 54 | 59 | 65 | 97 | 152 | 342 | 801 | 20.3x |
| 24x | 4 | 23 | 44 | 50 | 54 | 81 | 127 | 285 | 668 | 24.4x |
| 32x | 2 | 18 | 33 | 37 | 41 | 60 | 95 | 214 | 500 | 32.6x |
| 40x | 2 | 14 | 26 | 30 | 33 | 48 | 76 | 171 | 400 | 40.7x |
| 48x | 1 | 12 | 22 | 25 | 27 | 40 | 64 | 142 | 333 | 48.9x |
| Maximum | 0 | 6 | 9 | 10 | 12 | 18 | 31 | 17 | 103 | 158.1x |

The speeds above 48x (`$D031` bits 4-6), in a second run from 48x the same day, against the 1x
total above. With the float routines in the ROM, the core tops out at about 64x: 80x to 192x run
no faster than 64x. Maximum, with the float hooks answering in C, is about 2.5 times that:

| Speed | BM1 | BM2 | BM3 | BM4 | BM5 | BM6 | BM7 | BM8 | Total | Speedup |
|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| 48x | 2 | 12 | 22 | 25 | 27 | 40 | 64 | 142 | 334 | 48.8x |
| 64x | 1 | 10 | 17 | 21 | 22 | 33 | 47 | 107 | 258 | 63.1x |
| 80x | 1 | 9 | 17 | 20 | 23 | 32 | 47 | 106 | 255 | 63.9x |
| 96x | 2 | 9 | 18 | 20 | 23 | 32 | 47 | 106 | 257 | 63.4x |
| 128x | 2 | 9 | 18 | 20 | 23 | 32 | 47 | 106 | 257 | 63.4x |
| 160x | 2 | 9 | 17 | 21 | 22 | 33 | 47 | 106 | 257 | 63.4x |
| 192x | 1 | 10 | 17 | 21 | 22 | 33 | 47 | 106 | 257 | 63.4x |
| Maximum | 1 | 5 | 10 | 10 | 11 | 19 | 31 | 17 | 104 | 156.6x |

Machine code, which none of the BASIC hooks help, runs at about a third of that. The demo mode of
[c64-bitcoin-miner](https://github.com/ytmytm/c64-bitcoin-miner), a cc65 program hashing SHA-256
with 32-bit arithmetic, built to print the jiffies it takes to reach its winning nonce, hashed its
412 nonces in 2734 jiffies on that C64 under TeensyCPU, against 167952 on VICE's NTSC C64: 61×.

## Speed: the Ultimate 64's turbo registers

`TeensyCPUTurbo.h` answers the turbo registers of the Ultimate 64 and C64 Ultimate
([their documentation](https://1541u-documentation.readthedocs.io/en/latest/config/turbo_mode.html))
and holds the 6502 to the speed they select. The Ultimate keeps the VIC, SID and CIAs on the
C64's clock and gives its CPU extra slots in each cycle, with every I/O access taking a full one.
Here the chips are the real ones and each I/O access is already a bus cycle, so the 6502 is
governed instead: it may run as many cycles as real time, at the selected multiple of the
C64's clock, has paid for, and waits when it is ahead. The governor checks between runs of the
core, so an I/O access lands within a few microseconds of where it would at that speed, not on its
cycle. A lag of more than 2 ms (a long pass of the main loop) is dropped rather than caught up.

| Register | Modes | |
|---|---|---|
| `$D031` | Registers, TurboEnable | bits 0-3: speed index 0-15 (1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 16, 20, 24, 32, 40, 48x, the U64's table); bit 7: badline timing off. TeensyCPU's own, with bits 0-3 at 15: bits 4-6 at 1-6 select 64, 80, 96, 128, 160 and 192x, and at 7 maximum |
| `$D030` | TurboEnable | write bit 0: 0 = 1x with badline timing, 1 = the default speed; read bit 0: turbo on |
| `$D07A`, `$D07B` | Registers, TurboEnable | write: 1x, 20x (the SuperCPU's pair) |

Speed 0 (1x) is the C64's own: TeensyCPU hands the program back to the 6510, as below.

### Speeds above the Ultimate's

The U64's table stops at 48x, and TeensyCPU's core runs BASIC faster than that, so `$D031` has six
more speeds and maximum. The U64 leaves bits 4-6 unused, and Ultimate programs write them as 0, so
they keep the 16 speeds and read back what they wrote. A program that knows TeensyCPU writes them
with bits 0-3 at 15:

| `$D031` | Speed | With badline timing off |
|---|---|---|
| `$0F` | 48x, the U64's fastest | `$8F` |
| `$1F` | 64x | `$9F` |
| `$2F` | 80x | `$AF` |
| `$3F` | 96x | `$BF` |
| `$4F` | 128x | `$CF` |
| `$5F` | 160x | `$DF` |
| `$6F` | 192x | `$EF` |
| `$7F` | maximum: no governor, float hooks on | `$FF` |

Bits 4-6 count only with bits 0-3 at 15, so on an Ultimate, assuming it ignores them, each of these
is 48x, its fastest. `$D031` reads back what was written, and maximum, however it was reached (the
default speed, or `POKE 53296,1`), reads as `$7F`. A program that reads `$D031` and masks bits 0-3
sees 15 for all of them.

A selected speed the core cannot keep up with runs as fast as the core does. On the TR+ in an NTSC
C64, with BASIC's float routines run in the ROM as every selected speed runs them, the core tops
out at about 64x on the Rugg/Feldman mix: 64x to 192x each took about 257 jiffies, 63 times the
C64. Maximum, with the float hooks answering in C, took 104, about 2.5 times as fast, most of the
difference in the float-heavy BM8 (106 jiffies against 17). Any 6510 code tops out about there:
no hook helps plain machine code, so its maximum is already its ceiling, and the c64-bitcoin-miner
run under [Results](#results) came to 61x. The core runs about the same number of instructions a
second whatever they are, so code of short instructions or many I/O accesses tops out lower, in
multiples of the C64. 80x to 192x are 64x for now, and leave room for a faster core.
The tables under [Results](#results) give each speed's figures.

The governor paces the cycles the 6502 counts, and a float hook answers a routine of hundreds or
thousands of cycles in the time of an RTS: with the hooks on, a `FOR I=1 TO 2000:NEXT` at 2x
counted 1.24 million cycles where the ROM takes 1.96 million, and ran 3.4 times as fast as the
C64. So at any selected speed the float routines and the functions run in the ROM
(`BasicEmu.RomFloat`), and the C ports answer them only at maximum. The other hooks (CHRGET,
PTRGET, the variable and array searches, the index multiply, MOVFM and MOVMF) leave the 6502's
cycle count as the ROM would, so they stay on: `emu-model.test.mjs` checks that the count then
comes within 1% of the ROM's alone (within 0.01% for the loop above and the sine plot).

In Manual mode none is answered, and they reach the VIC as before (on a C128, `$D030` is its own
2 MHz switch, which TurboEnable mode keeps from it). The default speed may also be maximum, which
no register selects: no governor, as before. Badline timing on charges the governor the 25 x 40
cycles a frame the C64's badlines take, as an average while the screen is on: the core does not
know where the raster is. `IOH_TeensyCPU.c` sets the mode and the default (`TCPU_TurboMode`,
`TCPU_TurboSpeed`, `TCPU_TurboNoBadlines`; for now TurboEnable mode at maximum speed, so a
program's `POKE 53296,0` goes to 1 MHz and `POKE 53296,1` back to maximum, and `POKE 53297,N` sets
a speed); the profile prints the speed a command ran at. `turbo.test.js` checks the registers in
each mode and the governor's arithmetic.

### Moving between the 6510 and TeensyCPU

A program moves to the C64's own 6510 when it asks for 1 MHz, or writes a register that sets up
an interrupt only the real chips can deliver: `$D01A` with any enable bit, `$DC0D` enabling
anything but timer A, `$DD0D` enabling an NMI. The write has already reached the chip, so the
6510 takes the interrupt once it runs. At the next stop between two instructions,
`IOH_TeensyCPU.c` writes the emulator's RAM back by DMA (the RAM under I/O while the park loop has
`$01` at `$34`), brings the parked 6510 to resume code served from IO2 at `$DF00`, restores the
park routine's bytes and the NMI vectors behind it, and lets it run into the program's registers
(`TeensyCPUHandoff.h`). TDrive's handlers then answer the 6510's LOAD and SAVE.

While the 6510 runs, a late bus snoop watches its writes to `$D030` and `$D031` (`$D031` only on a
C128, where `$D030` is the machine's own 2 MHz switch), one test on each write cycle. A request for
speed that stands for 25 ms moves the program back: the 6510 is parked by NMI, its registers read
from the park routine's pushes and its RAM read whole with `$01` at `$34`. A program that turns
turbo off around each frame's raster work asks again within a frame, so it stays on the 6510. A
request made with VIC interrupts still on (`$D01A`) is refused: the program stays on the 6510.

So a program that needs the raster for some of its time can still borrow the Teensy's speed for the
rest, with the same `$D030` write that selects 2 MHz on a C128 and turbo on an Ultimate:

```
LDA #1 : STA $D030   ; world building, decompression: TeensyCPU's default speed
LDA #0 : STA $D030   ; back on the 6510, raster interrupts and all
```

What carries over and what does not: RAM, the registers, the 6510's `$00`/`$01` and the chips'
own state all do. The emulator takes CIA1 timer A's latch to be the KERNAL's, since a CIA's latch
cannot be read, and an interrupt the program set up while on the 6510 (other than timer A's) is
not delivered once it is back here. `handoff.test.js` runs the park routine and the resume code on
the 6502 core.

## Limitations

- **No C64 timing.** The jiffy IRQ is timed from the real clock, but raster effects, SID playback,
  delay loops and anything else timed by counting cycles run at the 6502's speed, not the C64's.
  A turbo register can bring that speed down to 1x (see [Speed](#speed-the-ultimate-64s-turbo-registers)),
  but only to within a few microseconds, never to the cycle.
- **Only the jiffy IRQ.** The emulated 6502 gets CIA1 timer A's interrupt, timed on the Teensy.
  The real chips' IRQ line reaches only the parked 6510, so raster interrupts (`$D01A`), CIA1's
  timer B and the TOD alarm never reach the program.
- **RAM under I/O never shows.** The flush skips `$D000-$DFFF`, where the parked 6510's port maps
  I/O and a DMA write would reach the chips. A character set, bitmap or sprite the VIC reads there,
  in bank 3, never appears on the screen. The program itself sees that RAM as the C64 would.
- **Video by frames.** The flush writes what the VIC shows by the register values last written,
  every 20 ms, so a split screen shows one mode.
- **The ROMs are patched.** A PEEK of a hooked ROM address reads `$02`, the JAM in the copy.
- **No cartridge, no ANE or LXA.** No cartridge is mapped, and ANE, LXA or a JAM in the program
  stops the run and goes back to the TR menu.
- **Nothing else gets DMA.** TeensyCPU is the Special IO, so the REU is not there, and the remote
  protocol's memory commands reach the emulator's RAM rather than the C64's
  ([How it runs the C64](#how-it-runs-the-c64)).
- **Probably no serial-bus drive.** Not tested: a real drive on the serial bus, a device TDrive
  does not answer, likely fails. The KERNAL drives the bus by toggling CIA2's lines in software,
  which on the Teensy's 6502 runs far faster than the drive's protocol allows.

RESTORE reaches the program: the NMI it sends the parked 6510 brings it back through the park
loop, which counts it, and each count is passed to the emulated 6502 as an NMI within 20 ms, so the
emulated KERNAL's NMI handler sees RUN/STOP-RESTORE.

## Development tools

### The host model

`emu-model.mjs` boots the real ROMs in `emu_model.c`, which stands in for the C64 on the other
side of the bus (`EmuBench.h`). It models CIA1's timer A and its IRQ, the VIC's raster and its
latch (the KERNAL's PAL/NTSC check reads both), and every other register as plain storage. At
BASIC's first prompt the model puts the listing in memory and types `RUN`.

Time is the C64's clock. From `RUN`, the 6502 runs `--speed` native cycles per C64 cycle; the boot
runs at the C64's own speed, since faster the KERNAL's PAL check finds NTSC. A bus read stalls it
`--read` cycles, a bus write or flushed byte costs `--write`, and an answered hook costs `--hook`.
`--native` is the C64's own CPU: speed 1, the bus free, and the VIC's badline cycles taken. On
`SinePlot.bas`, a type-in style hi-res sine plot, the native run takes 2301 jiffies (38.4 s),
against VICE's 38.5 s. `benchmarks.test.mjs` runs each Rugg/Feldman listing natively and at 20×
with the hooks. `CACHE_STATS=1` prints the run cache's hits and misses.

`emu_teensycpu.c` runs TeensyCPU itself on the host: `TeensyCPU.h` boots the TDrive KERNAL on
`BasicEmu.h`, and TDrive's drive answers the mailbox from C, with a D64 held in memory.
`emu-teensycpu.test.mjs` loads and runs the sine plot from device 8 that way.

### On the board: the emulator benchmark

`Source/C64/EmuBench` measures the core on a TR+, through the Debug Special IO (`IOH_Debug.c`).
For each of four runs (the emulator's code in flash or ITCM, the float routines emulated or in C)
the TR+ holds the C64, reads its BASIC and KERNAL ROMs by DMA, boots them in `EmuBench.h`, runs
`SinePlot.bas` to the end against the model's chips, and writes what it took to `$C000`. Build it
with `npm run build:c64 -- --project EmuBench`, set the Special IO to Debug, and launch
`EmuBench.prg`. It prints a column per run: the time, emulated cycles and instructions per µs, the
hook calls and their time, the interrupts' share, and the plot's checksum. `emubench-run.test.mjs`
runs the program against a model of the handler.

The ITCM, floats-emulated run is followed by `EmuMicro.h`, which splits the emulator's time per
instruction between dispatch, operand fetch and data access, and prints it to USB serial.
`emu_micro.c` runs the same cases on the host; the host's split is a guide to the Teensy's, not
its speed.

`EmuPlot.prg`, built with EmuBench, runs the ITCM run with the floats in C live: the writes the VIC
shows go to the C64 by DMA as they happen, and the plot is on the screen when the 6510 gets the
bus back. `emu-model.mjs`'s `live` option runs the same writes into a second C64's memory, and
`emuplot-run.test.mjs` runs EmuPlot against a model of the handler.

`Source/C64/DMAHoldTest` and the Debug handler's cycled hold measure what a long DMA hold does to
the C64's RAM, the reason the 6510 is parked.

### The float ports in VICE

The float ports were first measured as cartridge hooks on the real 6510, before the whole ROM ran
on the Teensy. Those tools still work on the ports:

- `vice-float.mjs` runs `Source/C64/FMultBench` (4,500 FMULTs, timed with CIA2) or the sine plot
  in VICE, natively or with the ports answering through VICE's binary monitor, optionally
  profiling the C64 at every KERNAL IRQ.
- `Source/C64/FloatHandoff` times, through the Debug Special IO, a TR+ answering one float routine
  for the 6510: hold the C64, read zero page by DMA, run the port, write back.
  `floathandoff-run.test.mjs` runs it against a model of the Debug handler.

## Running the tools

```bash
node tools/basic-accel/emu-model.mjs --speed 10,20,40 --read 3,75
```

```bash
node tools/basic-accel/basic-tokenize.mjs tools/basic-accel/SinePlot.bas SinePlot.prg
```

```bash
npm run build:c64 -- --project EmuBench
```

```bash
node tools/basic-accel/vice-float.mjs --program sine --model tr-plus --profile
```

`emu-model.mjs` and `emu_teensycpu.c` need only a C compiler and the BASIC, KERNAL and character
ROMs, found as VICE ships them or through `C64_BASIC_ROM`, `C64_KERNAL_ROM` and
`C64_CHARGEN_ROM`. The VICE script needs `x64sc` with the C64 ROMs and symbol file that VICE
ships (looked for in `/usr/share/vice/C64`), a C compiler, and `petcat` for the sine plot; on a
machine without a display it also needs `xvfb-run`. Some Linux packages of VICE leave the ROMs
out; `C64_BASIC_ROM` points the tests at a copy of `basic-901226-01.bin`.
