# BASIC float acceleration

An experiment in answering BASIC V2's slow float routines from the cartridge, transparently to
the C64 program. So far it covers:

- the four arithmetic routines (add, subtract, multiply and divide), from zero page or with an
  operand in memory;
- FIN, which parses a number from text;
- QINT and AYINT, which convert FAC to an integer.

Nothing here is in the firmware yet. This is the C ports, the evidence that they are
bit-exact, and a model of what they would gain. [Running the ROM on the Teensy](#running-the-rom-on-the-teensy)
is a second design built on the same ports.

| File | What it is |
|---|---|
| `Source/Teensy/BasicAccel/CbmFloat.h` | the routines in C, bit-exact with the ROM |
| `Source/Teensy/tests/cbm-float.test.js` | checks them against the ROM (`npm test`) |
| `Source/Teensy/tests/cbm-float-vectors.txt` | the ROM's results, so CI checks them without the ROM |
| `tools/basic-accel/float-cases.mjs` | the test cases, and the ROM routines run in `tools/lib/mos6502.mjs` |
| `tools/basic-accel/gen-float-vectors.mjs` | rewrites the vectors file from the ROM |
| `Source/C64/FMultBench/` | C64 benchmark: 4,500 FMULTs, timed with CIA2 |
| `tools/basic-accel/SinePlot.bas` | a type-in style hi-res sine plot in BASIC |
| `tools/basic-accel/vice-float.mjs` | runs either one in VICE, natively or with a modeled cartridge, optionally profiling |
| `Source/Teensy/BasicAccel/Cpu6502.h` | a 6502 core, for running the ROM on the Teensy |
| `Source/Teensy/BasicAccel/BasicEmu.h` | the C64 around it: a copy of RAM, banking, the bus, the hooks |
| `tools/basic-accel/emu-model.mjs`, `emu_model.c` | runs a listing on `BasicEmu.h` against a model of the C64, and times it |
| `tools/basic-accel/basic-tokenize.mjs` | a listing to a `.prg`, as the C64 crunches it |
| `Source/Teensy/BasicAccel/EmuBench.h` | a run of a listing on `BasicEmu.h` against a model of the C64, for the host model and the TR+ |
| `Source/C64/EmuBench/` | C64 side of the TR+ emulator benchmark |
| `Source/Teensy/BasicAccel/EmuMicro.h`, `tools/basic-accel/emu_micro.c` | the emulator's time per instruction, split between dispatch and memory |

## Where the hooks go

| Routine | Hooked at | Computes | Callers that meet there |
|---|---|---|---|
| FADDT | `$B86A` | ARG + FAC | `+`; FADD (`$B867`) after CONUPK; FIN's digit loop (`$BD8E`) |
| FSUBT | `$B853` | ARG − FAC | `-`; FSUB (`$B850`) after CONUPK; SIN and others |
| FMULTT | `$BA2B` | ARG × FAC | `*`; FMULT (`$BA28`) after CONUPK |
| FDIVT | `$BB12` | ARG ÷ FAC | `/`; FDIV (`$BB0F`) after CONUPK; DIV10 |
| FADD, FSUB, FMULT, FDIV | `$B867`, `$B850`, `$BA28`, `$BB0F` | as above, with ARG first unpacked from A/Y by CONUPK | POLY, SIN, LOG, EXP and the rest of the ROM's math |
| FIN | `$BCF3` | the number at TXTPTR | a number in program text (`$AE8F`, `$AEAD`); INPUT and READ (`$AC89`); VAL (`$B7DA`) |
| QINT | `$BC9B` | FAC's integer part, 32-bit in `$62-$65` | INT, GETADR (POKE/PEEK addresses), AYINT |
| AYINT | `$B1BF` | the same, for -32768 to 32767 | AND, OR, NOT, integer variables and array indexes |

At each T entry (FADDT and the rest), every input is in zero page (`$61-$70`), and every caller
leaves N/Z set from `$61`. Every caller of these entries in the BASIC and KERNAL ROMs was
checked for that. A cartridge can read memory with DMA. It cannot see A, X, Y or the flags. So
each port reports which registers and flags it determined (`Set`). The test checks that the ROM
leaves every other one as the caller had it.

The ports hand back to the ROM (`CbmFloat_Native`) only when the ROM would raise an error:
`?OVERFLOW ERROR`, `?DIVISION BY ZERO ERROR` or (AYINT) `?ILLEGAL QUANTITY ERROR`.

The arithmetic writes `$26-$2A`, `$56` and `$61-$70`. `$2A` is FDIVT's: its last quotient
store, `STA $29,X` with X = 1, lands one byte past the product.

### The operand entries: CONUPK folded in

FADD, FSUB, FMULT and FDIV take their operand's address in A/Y, which a cartridge cannot see.
It serves `STA $DE00 / STY $DE01` first (8 cycles) to learn them, then reads the operand's five
bytes, as the CPU sees them (a ROM constant reads as the ROM). Hooking these entries saves
CONUPK's 60 or so cycles. It also catches the calls POLY, SIN and the like make, which
otherwise reach the T entries only after CONUPK has run natively.

The operand can be in zero page: in BASIC's temporaries, or in FAC or ARG themselves. CONUPK
then reads some bytes it has just written. So the port reads operand bytes below `$100` from
the zero page as it stands at that moment, and the cartridge's five bytes only for the rest
(`CbmOperand`). The tests point operands into FAC, into ARG, and across the end of zero page.
These entries also write `$22-$23`, CONUPK's pointer.

### QINT and AYINT

QINT works in zero page only, with no register inputs. AYINT is QINT behind a range check.
FAC from `$90` up must be exactly -32768, which AYINT checks by FCOMP against its constant at
`$B1A5` (`90 80 00 00 00`), so FCOMP is ported too. The cartridge holds that constant itself.
They write `$62-$65`, `$68` and `$70`; AYINT's FCOMP also writes `$24-$25`. QINT's byte shifts
fill from `$68`: it stores `$FF` there first for a negative number, and the last shift count
after.

### FIN

FIN reads the text at TXTPTR (`$7A/$7B`) through CHRGET, and starts from the A and carry that
CHRGET left. Every caller arrives straight from CHRGET or CHRGOT, so both follow from the byte
at TXTPTR. (`$AEAD` arrives by a `CMP #'.'`, which leaves carry as CHRGET would.)

CHRGET is code in zero page (`$73-$8A`), and wedges patch it. The port runs its own copy, and
hands back to the ROM if the C64's is not the ROM's.

The cartridge passes FIN a window of the text from TXTPTR (`CbmText`). If FIN reads past the
end of the window, the port answers `CbmFloat_MoreText` rather than guess, and the cartridge
reads more and runs it again. Numbers in the sine plot read at most 30 bytes.

FIN reads `$68` and `$73-$8A`, besides the text. It writes `$22-$23` (DIV10's pointer to the
constant 10), `$26-$2A`, `$56`, `$5D-$70` and TXTPTR. On its way it runs MUL10 (which enters
FADDT at `$B877`, below the hook), DIV10, MOVAF and FDIVT. Their ROM routines are ported along
with it.

## Bit-exact includes the ROM's quirks

The ports follow the ROM instruction by instruction, flags included. The one exception is
FMULTT's shift-and-add loop, which is computed as five multiplies. Two of the ROM's quirks
matter:

- **MULSHF's extra signed shift.** If MULSHF (`$B983`) is entered with carry clear, it shifts
  the partial product an extra bit right, as a signed value. In FMULTT that happens for a
  second zero multiplier byte in a row. Leaving it out changes 17% of random products.
- **Fills from `$68`.** An add that shifts an operand by whole bytes fills them from `$68`,
  not with zeros.

The test runs 10,000 cases per routine against the ROM and compares every zero-page byte,
register and flag. The vectors file holds the ROM's results for 20,000 more per routine. A
separate run of 50,000 cases per routine also matched. FIN's cases are number-like text:
signs, spaces, points, exponents signed by characters or by the `+`/`-` tokens, over-long
exponents, and assorted terminators. In VICE, the benchmark's checksum and the sine plot's
bitmap are identical with and without the hooks.

## The VICE model

VICE has no TeensyROM, so `vice-float.mjs` uses VICE's binary monitor to stand in for the
cartridge:

1. An exec checkpoint stops the C64 at a routine's entry.
2. The script reads the zero page and the registers, runs the C port, and writes the result back.
3. It points the PC at a run of NOPs ending in RTS. The run takes as many cycles as the modeled
   cartridge would hold the C64 for.

The C64's own clock then measures the modeled run. While the monitor holds the C64, the C64
does not run, so the script's own time costs it nothing.

The cycle costs are a model (`COSTS` in the script), not a measurement:

| Model | Per call | Made of |
|---|---|---|
| `tr-plus` | ~116–147 | JMP into IO1 (3), thread hand-off (75), /DMA read of what the routine reads (16 for a T entry; 21 and a served `STA/STY` of A/Y for an operand entry; for FIN, `$68`, CHRGET and the text it used) and write-back of the changed bytes, bus turn (4), served register loads and RTS |
| `tr` | ~225–340 | no DMA: the CPU moves the bytes from served code, `LDA zp / STA $DExx` (7 per byte) and `LDA # / STA zp` (5 per byte) |
| `tr-plus-isr` | ~42–71 | `tr-plus` with no hand-off to thread mode: the port runs inside the PHI2 interrupt while the C64 is held |

The hand-off figure is the 70–80 cycles that [Constraints.md](../../docs/Architecture/Constraints.md)
gives for a WriteC64Spans slice. `tr-plus-isr` breaks the rule against new work on the PHI2
path, so it is a bound, not a design. Only a board can say what any of this costs.

VICE is started held at reset (`-initbreak reset`) until the checkpoints are installed. Without
that, the program is autostarted in warp mode while the script is still connecting, and its
first calls run unhooked. The benchmark run reports any FMULT calls it missed.

## Results (VICE 3.7.1, x64sc, PAL)

FMultBench, 4,500 calls, hooked at FMULT (`$BA28`), so CONUPK is part of what the cartridge
answers.

| Model | FMULT cycles/call | Speedup on FMULT | Speedup on the whole pass |
|---|---|---|---|
| native | 2026 | 1.0× | 1.0× (12.26 s) |
| `tr-plus` | 153 | 13.2× | 3.3× |
| `tr` | 362 | 5.6× | 2.6× |
| `tr-plus-isr` | 73 | 28.0× | 3.7× |

SinePlot.bas, plotting 320 points, with every routine hooked. The plot is the same bitmap in
every run.

| Model | Plot time | Speedup |
|---|---|---|
| native | 38.5 s | 1.0× |
| `tr-plus` | 11.9 s | 3.24× |
| `tr` | 16.3 s | 2.36× |
| `tr-plus-isr` | 9.7 s | 3.97× |

The same plot on `tr-plus`, adding one routine at a time:

| Hooked | Plot time |
|---|---|
| none | 38.5 s |
| FMULT | 26.8 s |
| + FDIV | 21.7 s |
| + FADD | 20.4 s |
| + FSUB | 20.4 s |
| + FIN | 13.8 s |
| + FADD, FSUB, FMULT, FDIV (CONUPK folded in) | 12.8 s |
| + QINT, AYINT | 11.9 s |

FADD is called most often but gains least. It is short natively, so a 116-cycle hand-off
leaves little of the saving. With a cheaper hand-off it gains much more. FIN gains most: every
constant in the program (`8192`, `320`, `50.93`) is parsed digit by digit, a MUL10 and an add
per digit, each time its line runs. Hooked, FIN's calls take about 18,000 adds and the DIV10
divides with them.

## What is left

`--profile` samples the C64 at every KERNAL IRQ (50 a second on PAL). It records the routine
that was running and the routines that called it, from the JSR return addresses on the stack.
The sine plot on `tr-plus` with every routine hooked, as a share of the remaining 11.9 s:

| Self time | Routine | What it is |
|---|---|---|
| 30% | (cartridge) | the modeled hand-offs themselves |
| 17% | FRMEVL | the expression evaluator |
| 10% | CHRGET | the interpreter reading program text, in RAM |
| 8% | FADD region | NORMLZ and FADDT's body, entered below the hooks, by INT (`$BCE6`) among others |
| 3% | ORDVAR | variable lookup |
| 3% | PTRGET | variable lookup |
| 3% | EVAL | the expression evaluator |

The candidates, roughly in order:

1. **A cheaper hand-off.** At 30% it is the largest single item, and every further hook pays
   it. On `tr-plus-isr` the same plot takes 9.7 s.
2. **INT** (`$BCCC`). It calls the hooked QINT, then normalizes natively through `$B8D2`.
3. **MOVFM, MOV2F, MOVAF.** They are short. They only pay off with a cheap hand-off, or merged
   into a neighboring hook.

The interpreter itself (FRMEVL, CHRGET, EVAL, PTRGET/ORDVAR, about 36% of what is left) does
not break into routines a hook could take.

## On hardware: the hand-off test

Every cost above rests on a modeled hand-off. `Source/C64/FloatHandoff` measures it on a TR+
through the Debug handler (`IOH_Debug.c`, "float hand-off test"). Nothing there hooks the ROM.
The C64 program asks for each answer itself, by writing `$DEF0`:

| `$DEF0` command | What the TR does |
|---|---|
| 1, ping polled | thread mode sets the status while the C64 polls for it; no hold |
| 2, ping held | holds the C64 by DMA from the ISR (as the REU does), takes it up in thread mode, lets it go |
| 3, routine `$DEF1` | holds the C64, reads `$22-$2A` and `$56-$70` by DMA, runs the port, writes back the spans that changed, lets it go |

`$DEF0` reads back the status. `$DEF2-$DEF7` hold the result's A, X, Y, P and Set.
`$DEF8-$DEFD` hold three TR-side times in nS: from the command write to thread mode taking
it up, in the port itself, and from taking it up to letting go. `$DEFF` reads `F`.

To run it:

1. Flash the TR+ with a build of this branch.
2. Build the programs and put them on SD or USB. `FloatHandoff.prg` and `FMultBench.prg` come
   out of `npm run build:c64 -- --project FloatHandoff,FMultBench`, in each project's `build/`
   folder. `node tools/basic-accel/basic-tokenize.mjs tools/basic-accel/SinePlot.bas SinePlot.prg`
   makes the sine plot. The last two give native timings on the same machine. The sine plot
   loops when it is done: RUN/STOP and RESTORE, then `PRINT PEEK(830)+256*PEEK(831)` gives its
   time in jiffies.
3. In the TR menu, set the Special IO to **Debug**, then launch `floathandoff`.

It runs for about ten seconds with the screen blank, then shows:

- the ping times, polled and held, in C64 cycles (min, avg, max);
- per routine, the average C64 cycles natively and answered by the TR+, and how many of the
  256 answers differed from the ROM's;
- per routine, the TR's average latency, compute and whole-job times in nS.

The held cycles include the DMA's own reads and writes. The real hook's served code and RTS,
about 15–25 cycles, are not included.

`floathandoff-run.test.mjs` runs the program on the ROMs against a model of the Debug
handler, so its logic is checked off the board. On a TR, the held commands report that
there is no DMA.

### Results on hardware

TR+, NTSC C128 in C64 mode, main image built from 901f006. Native runs had no Special IO;
the hand-off test ran with Debug.

Native, against the PAL model and VICE scaled to NTSC's clock and badlines:

| | Measured | Expected | |
|---|---|---|---|
| SinePlot | 2244 jiffies (37.4 s) | about 2234 | +0.4% |
| FMULT, per call (FMultBench) | 2049 cycles | about 2042 | +0.3% |
| FMultBench sum | `$EECA` | `$EECA`, on the ROMs in `mos6502.mjs` | same |

The hand-off test, 256 runs each, no answer different from the ROM's:

| | ROM | TR+ | TR side |
|---|---|---|---|
| Ping, polled | | 14 cycles | |
| Ping, held | | 8 cycles | taken up about 1.1 µs after the `$DEF0` write |
| FADDT | 354 | 95 | port 2.6 µs |
| FSUBT | 379 | 95 | port 2.2 µs |
| FMULTT | 1825 | 109 | port 1.1 µs |
| FDIVT | 2412 | 123 | port 14.6 µs |
| QINT | 432 | 95 | port 2.3 µs |
| AYINT | 443 | 95 | port 2.4 µs |

The test's third TR time reads 65535 for every routine. It is in nS, 16 bits, and the whole
job takes longer than 65.5 µs; the TR+ column gives it in C64 cycles. Most of a call is the
DMA: the zero page in, the changed span back, about a cycle a byte plus a few cycles a
transfer. The model's `tr-plus` cost (116-147 cycles a call) was a little pessimistic.

## Running the ROM on the Teensy

The hooks above leave two costs they cannot remove. Every hooked call pays a hand-off, 30% of
what is left of the sine plot. And the interpreter itself, about a third of the rest, does not
break into routines a hook could take. The other design runs the BASIC and KERNAL ROMs on the
Teensy, against a copy of the C64's RAM, with the 6510 held as the REU holds it:

- **RAM is a copy.** The 6502 reads and writes it at the Teensy's speed. A dirty bitmap marks
  what it writes, and about once a frame the bytes the VIC displays go to the C64. Those are
  the screen, the character set or bitmap, and the enabled sprites, by the `$DD00`, `$D018`,
  `$D011` and `$D015` values last written. Everything else stays dirty until the C64 gets its
  CPU back (`BasicEmuFlushAll`). RAM under I/O (`$D000-$DFFF`) is never flushed. The held
  6510's port maps I/O there, so a DMA write would reach the chip instead. A character set or
  bitmap the VIC reads there, in bank 3, does not show until the hand-back.
- **I/O goes to the bus** (`$D000-$DFFF` while the port maps it in), one access for each the
  6502 makes. Reads stall the 6502; writes need not. A read-modify-write on I/O writes the old
  value first, as the NMOS part does (`INC $D019` relies on it).
- **The 6510's port** (`$00/$01`) is inside the CPU, where DMA cannot reach, so the banking is
  modeled.
- **The hooks are direct calls.** `BasicEmuInit` puts a JAM in the copy of the ROM at each
  entry in the table above. The 6502 stops there and calls the C port with the real registers.
  The operand entries need no `STA $DE00` and FIN no text window. If the port declines, the
  instruction it covered runs. There is no hand-off.
- **Interrupts** come from the C64's chips through `Cpu6502IrqLine`, since with the 6510 held
  nothing else takes them. The KERNAL's IRQ runs on the 6502 here, keyboard scan included.

`Cpu6502.h` runs the 151 documented opcodes, and the undocumented ones whose NMOS behavior is
known (as VICE models it), and counts the cycles each would take on the real part. It stops at a
JAM, and at ANE ($8B) and LXA ($AB), whose result differs from one chip to the next; it makes
none of the real part's dummy reads. `cpu6502.test.js` checks every documented opcode against
`mos6502.mjs`: registers, flags, cycles and every write, from random states steered onto page
crossings, wraps and interrupts. The undocumented ones are checked the same way against a
reference built from `mos6502.mjs`'s documented halves (SLO is ASL then ORA) and VICE's ARR, SBX
and SHA/SHX/SHY/TAS; that a NOP with an address reads it is not checked, since the harness does
not record reads. `basic-emu.test.js` checks the banking, the bus, the hooks and the flush on
made-up ROMs.

### The model

`emu-model.mjs` boots the real ROMs in `emu_model.c`, which stands in for the C64 on the other
side of the bus. It models CIA1's timer A and its IRQ, the VIC's raster and its latch (the
KERNAL's PAL/NTSC check reads both), and every other register as plain storage. At BASIC's first
prompt the model puts the listing in memory and types `RUN`.

Time is the C64's clock. From `RUN`, the 6502 runs `--speed` native cycles per C64 cycle; the
boot runs at the C64's own speed, since faster the KERNAL's PAL check finds NTSC. A bus read
stalls it `--read` cycles, a bus write or flushed byte costs `--write`, and an answered hook
costs `--hook`. `--native` is the C64's own CPU: speed 1, the bus free, and the VIC's badline
cycles taken.

The native run checks the model: the plot takes 2301 jiffies (38.4 s), against VICE's 38.5 s.
Every run below draws the same bitmap, and no hook handed back to the ROM. "RUN to done"
includes clearing the bitmap and screen, which the program's own TI leaves out. A write costs
1 cycle and a hook 2.

| Run | RUN to done | Speedup | Plot, in TI jiffies | Bus reads | Bus writes |
|---|---|---|---|---|---|
| native | 72.6 s | 1.0× | 2301 | 17430 | 8719 |
| 10×, no hooks | 6.83 s | 10.6× | 216 | 1642 | 20616 |
| 10×, hooks | 2.59 s | 28.1× | 50 | 626 | 17793 |
| 20×, no hooks | 3.42 s | 21.2× | 107 | 826 | 17915 |
| 20×, hooks | 1.37 s | 53.1× | 26 | 330 | 17624 |
| 40×, no hooks | 1.72 s | 42.3× | 54 | 414 | 17684 |
| 40×, hooks | 0.76 s | 96.1× | 15 | 186 | 17507 |

The read cost is 3 cycles in that table. At 75, roughly the cost of waking `loop()` for each
read, no run changes by more than 3%. The plot makes about 13 reads a jiffy, all of them the
KERNAL's IRQ acknowledging CIA1 and scanning the keyboard. Nearly all the writes are bitmap and
screen bytes flushed to the VIC. The hooks remove 65% of the 6502's cycles (7.3 million
instructions from RUN, against 20.4 million). So what decides the result is the emulator's own
speed, which the model only assumes.

### The Rugg/Feldman benchmarks

`benchmarks/rugg-feldman-1.bas` to `-8.bas` are the eight BASIC benchmarks Tom Rugg and Phil
Feldman published in Kilobaud in 1977. Each adds to the one before: an empty FOR loop, then an IF
loop, arithmetic, constants, a GOSUB, an inner FOR loop, an array store, and last `^`, LOG and
SIN. The listings here were written from the published ones without a copy at hand, and are not
yet checked against the article. Each keeps the original lines from 100 on, and adds what the
model reads: line 90 zeroes TI through `TI$` (which creates no variable, so K stays the first
variable BASIC looks up), and the last line stores TI at 830-831 and 1 at 828 in place of `END`.
`benchmarks.test.mjs` runs each natively and at 20× with the hooks.

| | Native, TI jiffies | 20×, no hooks | 20×, hooks |
|---|---|---|---|
| BM1 | 81 | 4 | 3 |
| BM2 | 569 | 27 | 14 |
| BM3 | 1075 | 51 | 28 |
| BM4 | 1187 | 56 | 24 |
| BM5 | 1281 | 60 | 28 |
| BM6 | 1909 | 90 | 50 |
| BM7 | 3015 | 142 | 95 |
| BM8 | 6946 | 326 | 52 |

A jiffy is 1/60 s, on PAL too. BM8 is nearly all float work, which is what the hooks answer.

### What it does not do yet

- **Measure its speed on the Teensy.** That depends on `isrPHI2`, which still runs every cycle
  while the 6510 is held, and on where the code and the 92 KB of state live. The firmware
  would want the core in flash (`FLASHMEM`) and the state in RAM2 (`DMAMEM`). On the host it
  runs about 90 million instructions a second.
- **A way back in.** A resumed run (below) hands disk I/O to the 6510, and the rest of the
  program runs there. The wedge sees every statement, so it could hand the program to the
  Teensy again at the next one.
- **Keep time.** Raster effects, SID playback and anything else timed run at the 6502's
  speed, not the C64's.
- **Cartridges, ANE and LXA, the NMI.** None is modeled.

### On hardware: the emulator benchmark

`Source/C64/EmuBench` measures how fast `Cpu6502.h` runs on a TR+, which the model can only
assume. It uses the float hand-off test's routine command with `$DEF1` = 6 to 9, four runs:

| `$DEF1` | The emulator's code | The float routines |
|---|---|---|
| 6 | flash | emulated |
| 7 | flash | answered by `CbmFloat.h` |
| 8 | ITCM | emulated |
| 9 | ITCM | answered by `CbmFloat.h` |

For each run the TR+:

1. holds the C64 and reads its BASIC and KERNAL ROMs by DMA;
2. samples, for 10 ms, how much of thread mode's time the interrupts take with the C64 held;
3. boots the ROMs in `EmuBench.h` on the Teensy and runs `SinePlot.bas` (`SinePlotPrg.h`) to the end;
4. writes what it took to `$C000`, 32 bytes a run (`struct FTBench` in `IOH_Debug.c`), and lets go.

It is the work `emu_model.c` does with `--speed 1 --read 0 --write 0 --hook 0`, against the
same model of the C64's chips, so nothing reaches the real ones but the ROM reads. The C64
stays held for each whole run, and `loop()` waits with it. The emulator's ~96 KB of state is
on the heap (RAM2) for the run only. The PHI2 interrupt runs on every cycle throughout, as it
would in real use.

The ITCM runs use a second copy of the emulator and `CbmFloat.h`, compiled in a namespace of its
own with their functions `FASTRUN`; `Cpu6502Exec`, a second opcode switch that only a declined
hook reaches, stays in flash. That copy is an experiment's: about 40 KB of RAM1 code, which on
the TR+ crosses an ITCM bank and leaves 38,844 bytes free for locals instead of 71,644.

To run it, build the program with `npm run build:c64 -- --project EmuBench`, set the Special IO
to Debug, and launch `EmuBench.prg`. It prints a column per run:

| Row | What it is |
|---|---|
| run, ms | the Teensy's time from RUN to the plot's end |
| x 1mhz 6502 | emulated 6502 cycles per µs of emulating, the time in the hooks taken out: the speed `emu-model.mjs --speed` assumes |
| mips | emulated instructions per µs of emulating |
| hook calls | the float routines answered in C |
| ns a hook | the time in the hooks, by the cycle counter around `BasicEmuHook`, per call |
| in hooks, ms | the same, all told |
| irq, % | the share of thread mode's time the interrupts took while the C64 was held, sampled before the run. The runs themselves mask `isrPHI2`, as TDrive BASIC Emu's slices do, so their speeds leave it out; the live run (routine 10) needs it for its DMA and keeps it |
| ns an irq | the same, per interrupt: a gap of more than 40 cycles between two reads of the cycle counter |
| bitmap | the plot's checksum, against the model's on BASIC 901226-01 and KERNAL 901227-03 |

The times include what the interrupts take while they run, the hooks' as much as the emulation's.
Under the table, a line for each run that did not finish, or whose bitmap differs.

The ITCM, floats-emulated run (routine 8) is followed by `BasicAccel/EmuMicro.h`, which splits
the emulator's time per instruction and prints it to USB serial. Each case is one instruction 16
times over in a loop of 65,536 rounds, with the loop alone timed and taken off: a NOP is the opcode
fetch and the dispatch, and the other cases add their operand fetches and data accesses to that.
Its last line times `Cpu6502Read` and `Cpu6502Write` alone, in a C loop. `emu_micro.c` runs the
same cases on the host (`emu-micro.test.mjs` checks their instruction counts); the host's split
is a guide to the Teensy's, not its speed.

`roms read` sums the ROMs the TR+ read from the C64; on 901226-01 and 901227-03 they are
`$3D56` and `$C70A`. Other ROMs can draw the same plot, but the check assumes those.
`emubench-run.test.mjs` runs the program against a model of the handler.

The first board run, with only the flash runs and the speed taken over the whole run (TR+, NTSC
C128 in C64 mode):

| | Floats emulated | Floats in C |
|---|---|---|
| RUN to done | 4037 ms | 2651 ms |
| Emulated cycles per µs, over the whole run | 16.80 | 9.18 |
| Instructions | 20.4 M | 7.3 M |
| Hook calls | 0 | 62,882 |
| Bitmap | as expected | as expected |

The instruction counts are the model's. If the emulation ran at 16.8 cycles a µs in both runs,
the hooks took about 1.2 s, some 19 µs a call, where the model charges 2 C64 cycles. A call
saves about 691 emulated cycles, 41 µs, so answering in C was only about 2.2 times faster than
emulating the ROM. The new rows measure that directly, and the ITCM columns show how much of it
is fetching code from flash.

### On hardware: the sine plot on the C64's screen

`EmuPlot.prg`, built with EmuBench, asks for routine 10: the ITCM run with the float routines in
C, run live. The run is the benchmark's, against the same model of the C64's chips, but the writes
`EmuBenchLiveAddr` passes also go to the C64 by DMA as they happen, from RUN on:

- the RAM the VIC shows, as `BasicEmuFlushVideo` writes it once a frame of the model's time, and
  once more at the end;
- the VIC's registers and color RAM, as the 6502 writes them.

Nothing goes before RUN. Until the KERNAL booting on the Teensy sets `$D018`, the screen it
describes is at `$0000`, and the boot's flushes would write over the C64's own zero page, stack
and vectors. The CIAs and the SID get nothing. The KERNAL booting on the Teensy reads the model's raster, finds
PAL, and would set CIA1's timer for PAL on an NTSC machine. Reads all come from the model too: a
read of the real CIA1 would clear its interrupt flags, which the real KERNAL needs once the 6510
runs again.

When the 6510 gets its CPU back, at the `STA $DEF0` that asked for the run, the VIC is already
showing the plot. EmuPlot waits for a key, puts back the five VIC registers it saved, clears the
screen and prints how long the run took, how many float routines were answered in C, and any live
write whose DMA failed. `emu-model.mjs`'s `live` option (`emu_model --live`) runs the same writes
into a second C64's memory; `emu-model.test.mjs` checks that its bitmap and screen are the plot,
in bitmap mode. `emuplot-run.test.mjs` runs EmuPlot against a model of the handler.

On the board (TR+, NTSC C128 in C64 mode, image from e255f16), the plot showed correctly and the
C64 returned to BASIC. RUN to done took 2058 ms, with 62,882 float routines answered in C and no
live write failed. The same run without the live writes took 1887 ms in the benchmark, so sending
the screen, bitmap and VIC writes a byte at a time by DMA cost about 170 ms.

Adding the emulator to the firmware's one translation unit raised the compiler's inlining
budget. It now also inlines four existing functions into their callers, among them
`DMAWaitAssertReady` into `isrPHI2`. That is 192 bytes more of RAM1 code. The DMA assert's
timing is set by `WaitUntil_nS`, not by code length, but rerunning `FloatHandoff` with this
build checks the DMA paths on the board.

### On hardware: RUN on the Teensy

TeensyCPU makes RUN run the C64's own program on the Teensy, on a TR+. "BASIC with TeensyCPU" in
the TR menu's Utilities sets the Special IO to TeensyCPU (`IOH_TeensyCPU.c`) and runs
`Source/C64/TeensyCPU`'s program, which puts a wedge at `$02A7` in BASIC's statement loop (IGONE,
`$0308`), clears BASIC's program as NEW does, and returns, so the next program can be typed or
loaded straight in. NEW and LOAD leave the wedge in place; running the program again takes it
out.

Every statement goes through the wedge, which passes all but RUN to the ROM. At RUN it saves the
stack pointer and `$01` in its mailbox at `$02FE`, masks IRQs, and writes the run command to
`$DEF0`. Held, the TR+ reads
the C64's ROMs and its PAL flag (`$02A6`) by DMA, and runs from GONE's dispatch with RUN in A
(`EmuBenchResume`). The C64's RAM is fetched by DMA a page at a time, the first time the emulator
reads it; a page written all through first is never fetched. The keyboard, the VIC, the SID,
color RAM and CIA2's port A are read from the C64 by DMA, a byte at a time; CIA1's timer and
interrupt flags are the model's, on the Teensy's clock at the C64's rate. Writes to the VIC, the
SID, color RAM, the CIA ports, and the screen and bitmap the VIC shows, go to the C64 as they
happen. A program that reaches machine code through SYS runs it on the Teensy too.

The run ends where the 6510 must take over: at READY (`$A480`), at a JAM or undocumented opcode,
at an instruction that reads or writes IO1 or IO2 (`$DE00-$DFFF`, whose cartridge devices answer
only the C64's own cycles), at one that moves CIA2's ATN, CLK or DATA lines (the serial bus, which
DMA a byte at a time cannot clock), or after a minute. The CPU core takes such an instruction back
before it has changed anything (`CPU6502_ABORTABLE`), and the 6510 runs it after the hand-back:
a LOAD or SAVE from a program goes to the drive at full speed, and the rest of the program runs
on the 6510. The TR+ pushes an RTI frame and A, X and Y below the program's stack, flushes
every byte the program changed, and lets the C64 go. CIA1's interrupt is pending by then; the wedge's RTI brings back the
program's own I flag, so it is taken on the program's stack, not over the frame. The wedge restores the 6510 from the frame
and goes on from wherever the run stopped. If the run could not start (no memory, a failed ROM
read), the wedge runs RUN on the C64 as usual. After a run, `$DEF2`/`$DEF3` hold its
milliseconds, `$DEF4`/`$DEF5` the pages it fetched and `$DEF6`/`$DEF7` the DMA transfers that
failed: `PRINT PEEK(57074)+256*PEEK(57075)` gives the time. A run that never gives the C64 back
leaves the border green (it reached READY, so the flush stopped), yellow (the time limit) or red (an
instruction the 6510 runs); the border is the program's own again once the flush is done.

`emu-model.mjs`'s `resume` option (`emu_model --resume`) boots the model to READY with a listing
loaded, catches it at RUN as the wedge would, and runs `EmuBenchResume` against a second C64 made
from that state. `emu-model.test.mjs` checks the sine plot's bitmap on that C64 after the
hand-back, a PRINT loop's output, SYS into machine code and back, a JAM handed to the 6510 with
its registers, IO1, IO2 and the serial bus handed over on the instruction that reaches them, and
STOP breaking an endless loop. `teensycpu-run.test.mjs` runs the wedge itself on the real ROMs.

Not covered: RAM under the BASIC and KERNAL ROMs (DMA reads the ROM there while the held 6510's
`$01` maps it in), raster timing, RESTORE and NMIs, the plain TR.
`loop()` waits for the whole run: USB, TCP and NFC with it.

### On hardware: TDrive BASIC Emu

The "TDrive BASIC Emu" Special IO (`IOH_TDriveEmu.c`, TR+ only, experimental) runs BASIC and
TDrive's patched KERNAL on the Teensy from boot, so the C64 never runs BASIC itself: the
emulator's RAM is the Teensy's, and the C64's I/O and the screen the VIC shows are reached by
DMA. LOAD and SAVE on TDrive's devices are answered in C (`BasicAccel/TDriveEmu.h`), so a program
loads from the BASIC prompt without leaving the emulator. The emulator runs in 1 ms slices from
`loop()`, so USB, TCP and the drive keep running.

While it runs, the remote protocol's WriteC64Mem, WriteC64Spans and ReadC64Mem
([ControlComms.md](../../docs/ControlComms.md)) reach the emulator's RAM, not the C64's: DMA to
the C64 would land under the emulator's copy, which the next flush writes back over it. So a host
that types into the keyboard buffer (`$0277` and `$C6`) is read by the emulated KERNAL. Reads see
ROM and RAM as the emulated `$01` maps them, as DMA sees the C64's; `$D000-$DFFF`, where that maps
I/O in, still reaches the C64's chips. WriteC64Spans's LockToStore is refused: the store it waits
for is the emulated 6502's, which no bus snoop sees.

The Rugg/Feldman benchmarks on an NTSC breadbin C64, loaded with TDrive at the BASIC prompt, in
TI jiffies; each listing's last line is `PRINT TI:END` in place of the model's store. Native is
the same listing on the same C64 at the stock BASIC prompt. The model's native times above are
PAL, and 2.5% higher on every benchmark: after badlines, an NTSC jiffy leaves the CPU about 16,050
cycles to PAL's 15,590, 2.9% more.

| | Native | TDrive BASIC Emu | Speedup |
|---|---|---|---|
| BM1 | 79 | 2 | about 40× |
| BM2 | 555 | 10 | 56× |
| BM3 | 1048 | 20 | 52× |
| BM4 | 1157 | 19 | 61× |
| BM5 | 1249 | 22 | 57× |
| BM6 | 1861 | 36 | 52× |
| BM7 | 2941 | 60 | 49× |
| BM8 | 6773 | 43 | 158× |

A one-jiffy timer makes the short runs coarse: BM1 is 2 jiffies give or take one. BM8's
profile (printed to USB serial for any command of 100 ms or more) puts 63% of its time in
emulation and 33% in the hooks, at about 81 ARM cycles a 6502 instruction.

Two things the speed depends on:

- **`isrPHI2` is masked during a slice.** It runs every bus cycle, and with nothing for it to
  answer it took 41% of the Teensy's CPU; masking only PHI2's GPIO interrupt bit roughly halved
  every benchmark's time. It is unmasked for each transfer and between slices.
- **The C64 is not held while the emulator runs.** The first version held it by DMA for the
  whole run. A held C64 still runs a RAM access in every phase 2, on an address bus nobody
  drives, and on a breadbin C64 and a C128 that rewrote one DRAM row's cells in one chip
  (one bit at the same low address byte in every page), after seconds on the C64 and within
  floats of 1 ms on the C128; a hold reading one address throughout came out clean. So once it
  boots, an NMI sends the 6510 to a `JMP` loop at `$1FF0` (the VIC never sees `$1000-$1FFF`, so
  the video flush never writes it), and each transfer takes the bus for itself only, on the next
  cycle. That costs the benchmarks nothing. Each transfer still leaves a few cycles undriven
  around it: BM8 holds the C64 about 500 times a second, mostly the jiffy IRQ's CIA accesses,
  and the sine plot about 4,200. Whether scattered cycles like these ever do damage has not
  been tested over a long run. `Source/C64/DMAHoldTest` and IOH_Debug's cycled hold measure
  it: floating and driven turns of set lengths, with the Teensy checking RAM before and after.

## Running it

```bash
npm run build:c64 -- --project FMultBench
```

```bash
node tools/basic-accel/vice-float.mjs --program bench
```

```bash
node tools/basic-accel/vice-float.mjs --program sine
```

```bash
node tools/basic-accel/vice-float.mjs --program sine --model tr-plus --profile
```

```bash
node tools/basic-accel/emu-model.mjs --speed 10,20,40 --read 3,75
```

`emu-model.mjs` needs only a C compiler and the BASIC, KERNAL and character ROMs, found as VICE
ships them or through `C64_BASIC_ROM`, `C64_KERNAL_ROM` and `C64_CHARGEN_ROM`. The VICE scripts
need `x64sc` with the C64 ROMs and symbol file that VICE ships (looked for in
`/usr/share/vice/C64`), a C compiler, and `petcat` for the sine plot. On a machine without a
display it also needs `xvfb-run`. `--routines` limits which routines are hooked, by the names in `ROUTINES` in
`float-cases.mjs` (`faddt`, `fadd`, `fin`, `qint` and so on). Some Linux
packages of VICE leave the ROMs out; `C64_BASIC_ROM` points the test at a copy of
`basic-901226-01.bin`.
