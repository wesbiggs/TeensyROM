# TeensyROM+ light pen (prototype)

The TR+ can make the VIC-II latch a light pen position, so that light pen software reads `$D013`/`$D014` and the light pen flag in `$D019` as if a pen were held to the screen. For now the pen is the USB mouse: movement moves it, and the left button holds it to the screen. The aim is a touch screen.

TR+ only (Fab 0.4): it needs full DMA. The handler is [`IOH_LightPen.c`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/IOH_LightPen.c); the job that runs the bus is [`LightPenJob.h`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/LightPenJob.h), and the timing table is [`LightPenMath.h`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/LightPenMath.h).

## Trying it
**Test + Diags → Light Pen Test (USB mouse pen)** starts [`LightPenTest`](../Source/C64/LightPenTest/source/LightPenTest.asm) with the handler running. The program reads the light pen the plain way (once a frame: the `$D019` flag, then `$D013`/`$D014`) and puts a white cross on the latch. The yellow cross is where the TR is aiming; move the mouse to steer it, hold the left button, and the white cross should sit on it. `DIFF` is the latch minus the aim, and `AVG8` the mean of the last 8 latched X values, in eighths. **D** turns dithering on and off.

## How it works
The VIC's LP input is wired to CIA1 port B bit 4 and control port 1's fire line, not to the cartridge port. So the TR takes the bus by DMA and, in the cycle the beam passes the aim, writes CIA1's DDRB with bit 4 set while PRB's bit 4 is 0: PB4 drives low, and the VIC latches. A second write puts DDRB back. The CPU is halted throughout, so it never sees PB4 low.

To land on the right cycle, the job reads `$D012` once a cycle until it changes: that cycle is the first of a line. It counts on to the aim's cycle in the aim's line, strikes, releases the bus and leaves a countdown that the handler's cycle handler counts down. The next job starts about 24 cycles before the aim's line a frame later, and syncs on `$D012` again.

Measured in VICE x64sc, a write `D` cycles after `$D012` changes latches `$D013 = (4·D − 46) mod W` (W = 252 PAL, 256 NTSC) on a 6569, one less on an 8565, 8562 or 8564, and `$D014` = the line.

## Dithering
A DMA write lands on a whole cycle, so a strike's X moves in steps of 4 in `$D013` (8 pixels), while `$D013` itself counts 2 pixels. With dithering on, the job strikes on the cycles either side of the aim in turn, by error diffusion: an aim 1 unit above a step latches the step above 1 frame in 4. Any 8 reads in a row then average exactly to the aim, and any 5 to within 8/5 pixels, so a program that averages its reads (most do, since real pens jitter) gets the aim to 2 pixels. A program that uses each read as it comes sees the latch move 8 pixels between frames, which is why it starts off.

## Limits
* One latch a frame, the VIC's own rule.
* X in steps of 4 in `$D013` (8 pixels) per read; see Dithering for 2-pixel averages.
* The aim reaches the left border's edge, before X wraps to 0 (`$D013` `$F6`-`$FA` PAL, `$F9`-`$FD` NTSC). An average across the wrap means nothing, as it does for a real pen.
* On a bad line the VIC holds the bus across the visible part of the line, so the strike moves to the next line: Y is one line low there (1 line in 8 of the text area).
* It strikes only while CIA1's DDRB is `$00`. It leaves PRB's latch at `$00`, as the KERNAL leaves it.
* The CPU is halted for up to about 90 cycles a frame while the pen is down (about 145 on a bad line), from about 20 cycles before the aim's line to its column.
* Untested on hardware. A real CIA may put the latch a cycle off VICE's table: `LightPen_XTrim` corrects that.

## Registers
Read-only, at `$DE00` while the handler runs:

| Offset | Reads |
|:--|:--|
| `+0` | the `$D013` value aimed at |
| `+1` | the line aimed at, low 8 bits |
| `+2` | bit 0 pen down, bit 1 last strike skipped (DDRB not `$00`), bit 2 last job lost sync, bit 3 dithering on; writing bit 3 turns dithering on or off |
| `+3` | strikes, counting up |
| `+4`-`+6` | `TRL` |

## Touch screen
`LightPen_SetPen(Down, X, Y)` takes an absolute position in latch units, X unwrapped (negative for the left border before the wrap) so the axis is continuous. A USB touch panel reports absolute positions as a HID digitizer, which USBHost_t36's `DigitizerController` reads; mapping its range onto the visible part of the frame (PAL `$D013` 12 to 171 and lines 51 to 250 for the text window) is the remaining step.
