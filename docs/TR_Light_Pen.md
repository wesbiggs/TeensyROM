# TeensyROM+ light pen (prototype)

The TR+ can make the VIC-II latch a light pen position, so that light pen software reads `$D013`/`$D014` and the light pen flag in `$D019` as if a pen were held to the screen. For now the pen is the USB mouse: movement moves it, and the left button holds it to the screen. The aim is a touch screen.

TR+ only (Fab 0.4): it needs full DMA. The handler is [`IOH_LightPen.c`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/IOH_LightPen.c); the job that runs the bus is [`LightPenJob.h`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/LightPenJob.h), and the timing table is [`LightPenMath.h`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/LightPenMath.h).

## Trying it
**USB Light Pen** is a Special IO setting, so any program launched with it set can read the pen. With Special IO On it is also a Multi IO service (key **u** on the TeensyROM General settings page), beside a MIDI interface, the REU, TDrive and the rest of a set that fits, but not SwiftLink, the USB mouse or GeoRAM ([Special_IO_Services.md](Special_IO_Services.md)). A USB touch screen, a USB mouse, or both steer it: a touch holds the pen to the screen where the finger lands, and the mouse moves it from there (or from the middle of the screen), its left button holding it down. **Utilities → Light Pen Setup** sets it for its own launch and starts [`LightPenTest`](../Source/C64/LightPenTest/source/LightPenTest.asm) with the handler running. The program reads the light pen the plain way (once a frame: the `$D019` flag, then `$D013`/`$D014`) and puts a white cross on the latch. The yellow cross is where the TR is aiming; move the mouse to steer it, hold the left button, and the white cross should sit on it. `DIFF` is the latch minus the aim, and `AVG8` the mean of the last 8 latched X values, in eighths. `BUTTON` is the pen's button as any program reads it (control port 1's up and left lines: NONE, UP, LEFT or BOTH), so it shows a real pen's button too. **D** turns dithering on and off.

### Settings
Saved in EEPROM 4251, and set with Light Pen Setup's keys (row 19 shows them, row 20 what is plugged in):
| Key | Bit | Setting |
|:--|:--|:--|
| **D** | 0 | dithering, off by default |
| **T** | 1 | the touch screen, on by default (the bit set turns it off) |
| **M** | 2 | the mouse, on by default (the bit set turns it off) |
| **P** | 3 | the pointer, off by default |
| **B** | 4-5 | the button: OFF (0, the default), LFT (1), UP (2) or HLD (3); each press steps to the next |

Calibration applies to the touch screen only; dithering and the button apply to either.

### Button
A real pen's button, a tip switch or a side button, is on one of control port 1's joystick lines, and light pen software reads it at `$DC01`. Pens differ, so **B** picks one of three ways (pens whose button is a paddle input, POTX or POTY, are out of reach: those lines are analog and only on the control port):

| Mode | Line | Press |
|:--|:--|:--|
| LFT | left (pin 3, PB2) | two strikes after the pen goes down, for 100 ms |
| UP | up (pin 1, PB0) | the same |
| HLD | left (pin 3, PB2) | from the first strike for as long as the pen is down, for software that takes a reading only while the button is held |

The TR presses the way it strikes, by DMA: it sets the line's DDRB bit with PRB's bit at 0, so the line drives low, and later puts DDRB back to `$00`. In LFT and UP the press waits two strikes after the pen goes down (a touch, or the mouse's left button), so the program has a latch to see where the pen is, and lasts about 6 frames, then lets go until the pen goes down again. A tap shorter than two frames still gets the whole press, once it has had one strike. In HLD the press goes on with the first strike's job, just after the strike, and lets go when the pen lifts. `+2` bit 4 reads 1 while the TR is pressing.

* It presses only while DDRB is `$00` (or holds its own press), so a program that drives port B, or sets DDRB itself, is left alone.
* A program that sets DDRB back to `$00` just before it reads the button undoes the press and doesn't see it. GEOS's light pen driver does that; GEOS gets its clicks from the TR's own mouse driver instead (see [TR_USB_Mouse.md](TR_USB_Mouse.md)).
* While the button is held the keyboard sees that line's row held in every column, as it does for a real pen's button or a joystick in port 1: for left, row 2 (CRSR right, A, D, G, J, L, ; and CTRL); for up, row 0 (DEL, 3, 5, 7, 9, +, £ and 1). A program that reads the keyboard during a press may see a key; set `$DC00` to `$FF` before reading `$DC01` to read the button alone.
* Switching away from the handler while a press is on leaves the line low until the C64 resets or a program sets DDRB; going back to the TR menu resets it.
* The logic is `LightPen_Button` in [`IOH_LightPen.c`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/IOH_LightPen.c), and the bus side `LightPen_SetButton` and the strike job in [`LightPenJob.h`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/LightPenJob.h).

### Pointer
With **P** on and a USB mouse plugged in, the TR draws an arrow by DMA where the pen is, so it can be steered before it is pressed. It takes a sprite the program has off in `$D015`, the last one free (sprite 7 first); with all eight on it draws none. The shape goes in the tape buffer at `$0340` (sprite block 13), so it shows only while the VIC uses bank 0, as BASIC and most text programs leave it; in another bank it stays off, and a program that uses the tape buffer will find the arrow there. Each update (every frame or so) reads back the sprite's position and shape pointer: if the program has changed them, it has taken the sprite, and the arrow moves to another free one. A program that switches the sprite off without taking it gets it back on. A program that reads `$D015`, sets a bit of its own and writes it back keeps the arrow's sprite on too, and the TR goes on drawing the arrow there, which is right unless the program meant to take that sprite without moving it. The logic is in [`LightPenPointer.h`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/LightPenPointer.h).

## Games
Two small games in [`Source/C64/LightPenGames`](../Source/C64/LightPenGames/README.md) show what a program can do with it. On a TR+ both are in the TR menu's **Games** folder and start with the USB Light Pen Special IO set; both also read a real light pen.

* **C=jeweled**: a gem-matching puzzle. Tap a gem, then tap or drag onto a neighbor to swap them.
* **Angry Breads**: press on the loaf in the sling, pull it back and let go to throw it into the bin, six bins in all.

Minesweeper reads the light pen too, alongside its mice and joystick: **Games → Minesweeper (light pen)** starts it with the USB Light Pen Special IO set, and the plain Minesweeper entry keeps the USB mouse. Touch a cell and lift to open it; stay on one cell for 20 frames to flag it. Its own arrow hides while the pen is down and comes back when a mouse or joystick moves.

## How it works
The VIC's LP input is wired to CIA1 port B bit 4 and control port 1's fire line, not to the cartridge port. So the TR takes the bus by DMA and, in the cycle the beam passes the aim, writes CIA1's DDRB with bit 4 set while PRB's bit 4 is 0: PB4 drives low, and the VIC latches. A second write puts DDRB back. The CPU is halted throughout, so it never sees PB4 low.

The TR can't take the bus in just any cycle. The 6510 makes a write even with `/DMA` held, and with the address bus taken away the write is lost, so a start just before a write (an interrupt's pushes to the stack, say) can crash the program. The firmware's safe start (`DMA_S_StartAsynch`) waits for a read after a write, or a read while the VIC holds the bus (a bad line or a sprite fetch), but after 5000 reads in a row it starts anyway, and the cycle after can be a write. That is the likely reason the test program fell to READY now and then on a real C64. So the handler's cycle handler starts the job itself, only in a write cycle (the firmware then asserts at the read after it) or a read with BA low, and never after reads alone. A program that only reads, such as a loop polling `$D012`, gives no write, so the start comes at the next bad line, sprite fetch or interrupt, which can be lines after it was asked for. With the screen off and no interrupts there is no safe start at all: the handler gives up after 100 ms (`STUCK` counts it) and asks again.

So the job asks for the bus a lead of some lines before the aim's line, and holds it until the strike. Once it has the bus it reads `$D012` once a cycle until it changes: that cycle is the first of a line. From there it counts cycles, one per bus cycle, to the aim's cycle in the aim's line, so the count stays exact across bad lines and sprite fetches. It strikes, puts the port back, releases the bus and leaves a countdown that the handler's cycle handler counts down to the next start, a frame later.

The lead adapts, separately for each band of 32 lines, since an aim in the text area finds a start at a bad line within 8 lines while one in the top border may have to reach back to the frame before's last bad line. A start that comes after the strike it was asked for, or a job that had the bus in time but could not sync before the aim's line, doubles that band's lead at once, and that length is remembered as one that missed. A start that comes early does not. After 16 strikes in a row that each left room, it shortens by one line, but not to a length that missed in the last 1024 strikes. A strike leaves room when it started at least two lines before the aim's line, and either at once or after waiting two lines or more: a start that waited under two lines was waiting for an event that asking a line later would come after. The lead starts at 9 lines and stays between 2 and 120, which on PAL reaches from the last bad line round to just before the first.

Measured in VICE x64sc, a CPU write `D` cycles after `$D012` changes latches `$D013 = (4·D − 46) mod W` (W = 252 PAL, 256 NTSC) on a 6569, one less on an 8565, 8562 or 8564, and `$D014` = the line. On a real C64 a TR+ strike by DMA latched 8 pixels right of that, as a CPU write a cycle later would, so the job strikes a cycle earlier (`LightPen_StrikeLate`).

## Dithering
A DMA write lands on a whole cycle, so a strike's X moves in steps of 4 in `$D013` (8 pixels), while `$D013` itself counts 2 pixels. With dithering on, the job strikes on the cycles either side of the aim in turn, by error diffusion: an aim 1 unit above a step latches the step above 1 frame in 4. Any 8 reads in a row then average exactly to the aim, and any 5 to within 8/5 pixels, so a program that averages its reads (most do, since real pens jitter) gets the aim to 2 pixels. A program that uses each read as it comes sees the latch move 8 pixels between frames, which is why it is off until turned on. The setting is saved in EEPROM (4251, bit 0), so it stays as last set, for both light pen options.

## Limits
* One latch a frame, the VIC's own rule.
* X in steps of 4 in `$D013` (8 pixels) per read; see Dithering for 2-pixel averages.
* The aim reaches the left border's edge, before X wraps to 0 (`$D013` `$F6`-`$FA` PAL, `$F9`-`$FD` NTSC). An average across the wrap means nothing, as it does for a real pen.
* On a bad line the VIC holds the bus across the visible part of the line, so the strike moves to the next line: Y is one line low there (1 line in 8 of the text area).
* It strikes only while CIA1's DDRB is `$00`, or holds the TR's own button press. It leaves PRB's latch at `$00`, as the KERNAL leaves it.
* The CPU is halted from the start to the strike while the pen is down. Where a bad line comes every 8 lines, that is about 10 lines a frame (around 600 cycles). For an aim in the top or bottom border, a program that only reads gives no start after the frame's last bad line, so the lead grows to reach back to it, and the CPU can be halted for up to about 120 lines on PAL (about 7500 cycles, 40% of the frame). An interrupt or a sprite a few lines before the aim cuts that short.
* A program that only reads, with the screen off and no interrupts, gets no strikes.
* While the TR holds the bus the CPU sees none of the lines that pass, so a program that waits for `$D012` to equal one line can miss it and stall for as long as the pen is down. A Dec 20 test showed this with the pen in the top rows, where the hold reached back across the test program's line `$FB`. The test program now waits on the VIC's raster flag in `$D019` instead, which latches even while the bus is held; a raster interrupt does the same.
* The button is a fixed press after each pen-down (see Button), not a separate control: the TR can't tell a touch meant to point from one meant to click. With **B** off the TR is a pen without a button: a touch or a held mouse button makes it strike, and lifting stops it. A program can read the TR's pen-down bit at `+2` either way.
* Hardware tests (Dec 19, one C64 with a TR+): the first gave no strikes, as the old job asked for the bus only 24 cycles ahead; the second struck every frame, 8 pixels right of the aim, and now and then crashed to READY. `LightPen_StrikeLate` and the start above answer those two; not yet tested on hardware.

## Programs that also work with a real pen
A program that reads `$D013`/`$D014` the plain way works with both, with these differences on a real pen and a CRT:
* A real pen latches whenever it sees a bright enough part of the picture, held against the screen or not, and sees nothing over dark areas. With the TR, a latch means the screen is touched. So don't take "a latch came" as "pressed" alone: read the button too (port 1's direction lines, or the TR's `+2` when the TR's ID is there).
* Real pens jitter by a few units and sit a few pixels off, by pen and monitor, so average a few reads and let the user calibrate an offset; both are harmless with the TR.
* Check `$D019` bit 3 to know a read is new, since the latch holds its last value between latches.

## Registers
Read-only, at `$DE00` while the handler runs:

| Offset | Reads |
|:--|:--|
| `+0` | the `$D013` value aimed at |
| `+1` | the line aimed at, low 8 bits |
| `+2` | bit 0 pen down, bit 1 last strike skipped (DDRB not `$00`), bit 2 last job lost sync, bit 3 dithering on, bit 4 the TR is pressing the button (either line); writing bit 3 turns dithering on or off |
| `+3` | strikes, counting up |
| `+4`-`+6` | `TRL` |
| `+7` | jobs run (each takes the bus once), counting up |
| `+8` | the last job's `$D011` |
| `+9` | the last job's CIA1 DDRB |
| `+10` | the line the last job synced on, low 8 bits |
| `+11` | the firmware's `DMA_State` (0 idle, 3 a job running; 7-9 waiting for the safe start) |
| `+12` | jobs that lost sync, counting up |
| `+13` | strikes skipped because DDRB was not `$00`, counting up |
| `+14` | starts asked for, counting up |
| `+15` | starts given up after 100 ms with no bus, counting up |
| `+16` | the lead, in lines |
| `+17` | touch panel calibration (see Touch screen); bit 6 set while the touch screen is on |
| `+18`-`+25` | the calibration's two points in panel units, 16 bits each, low byte first: first touch X, Y, second touch X, Y |
| `+26` | the settings (bits 0-5 as in Settings; writing them changes them), and bit 6 a USB mouse plugged in, bit 7 a touch panel plugged in |
| `+27` | the pointer's sprite, 0-7, or `$FF` for none |

The test program shows `+7` to `+16` and the status byte on rows 11 to 13. While the pen is down, the TR also prints the same counters to its USB serial port once a second, as a line starting `LightPen:`.

## Touch screen
A touch holds the pen to the screen where the finger lands, and lifting it lifts the pen.

The panel is read as a USB HID digitizer, the Touch Screen, Pen or Digitizer collection a touch panel reports ([`LightPenTouch.h`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/LightPenTouch.h)). USBHost_t36's own `DigitizerController` only takes a vendor collection, so this reads the standard one. It keeps the first contact of each report, so one finger steers the pen. Many panels also offer an absolute mouse, which they report on until switched to multi-touch, so a mouse on the same device as a touch screen is read the same way, button 1 standing for the touch. A mouse on any other device is left to the USB mouse driver. Under a Special IO with the TR's USB mouse registers, the panel's touch shows there instead, and the TR's GEOS driver puts the pointer under the finger: see [TR_USB_Mouse.md](TR_USB_Mouse.md).

A host computer can be the touch screen too, over USB serial or TCP, with the remote protocol's [Mouse Input](ControlComms.md#mouse-input) command: its absolute reports go in as a panel's whose range is 0 to 65535 each way, so the pen, the touch registers, the gestures below and the calibration all take them as they take a panel's. A tablet app that shows the C64's picture and sends its touches makes the tablet the screen.

Tried so far on a HAMTYSAN 10.1" panel (USB `27C0:0859`, "TouchScreen") on a Mac, which showed its descriptors: a touch screen with ten fingers, X 0 to 16383 and Y 0 to 9599, and an absolute mouse with the same ranges. Of its two USB-C ports only one carries touch: on that panel, the one its power adapter was first plugged into; the other shows only a WCH device with no touch input. Power goes on the other port, and the touch port to the TR's USB host port. The panel uses three USB HID interfaces, which is all the TR has, so another HID device on a hub beside it may not get one.

The panel's position becomes the pen's through two reference points. Until a calibration sets them, the panel's whole range stands for the whole visible frame, borders included (PAL lines 16 to 299, NTSC 22 to 262), which is close for an HDMI converter that shows the frame edge to edge. To calibrate, press **C** in Light Pen Setup: the yellow cross moves to a target near the top left of the text window; touch it and lift, then do the same where it moves, near the bottom right. Both targets sit inside the text window, since the border hides sprites. Rows 15 and 16 show the state, and row 17 the two points as the panel read them, X and Y in hex (`+18`-`+25`); until a calibration, they are the panel's own corners. Two touches too close together are ignored. A finished calibration is saved in EEPROM, 4 bytes at 4247-4250 (written once the pen is up and no bus job is pending, since a flash write holds off interrupts) (each touch's X and Y as a share of the panel's range, 0-255), and applied whenever the handler starts and the panel reports its range. Saving it this small costs at most one $D013 step (2 pixels) across and a line or two down. It is done once per panel and converter setting; after a calibration loaded from EEPROM, row 17 shows the points rebuilt from those bytes. All zero, as a settings reset leaves them, means none.

Register `+17` carries it: bits 0-1 the step (0 none, 1 or 2 waiting for that target's touch), bit 5 a panel connected, bit 6 the touch screen setting, bit 7 calibrated. Writing 1 starts a calibration, and 0 cancels it, forgets the saved one and goes back to the panel's range. While the pen is down, the serial log adds a `LightPen touch:` line with the panel's raw position and range.

### Gestures (TR+)
With a touch screen plugged in, whatever Special IO is running:
* **Swipe up from the bottom border** (start in the panel's bottom 15% and rise a quarter of its height, within 1.5 seconds) to go back to the TR menu, as the menu button does.

In the TR menu:
* **Tap a line** to highlight it, and **tap the highlighted line** to open it.
* **Tap an F-key command** on the bottom two rows (F1, F3, F5, F7) to use it.
* **Swipe left or right** (a quick sideways stroke across a fifth of the panel) for the cursor left or right keys, which turn the page. In the text viewer they do the same as those keys there.
* A tap anywhere also answers "press any key".

Taps are placed through the saved touch calibration, or the panel's whole range without one. The TR sends each to the menu with its IRQ handshake (`ricmdKey`, `ricmdTouch`, `rwRegTouchCol` in `Menu_Regs.h`); the gestures themselves are in [`TouchGesture.h`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/TouchGesture.h).
