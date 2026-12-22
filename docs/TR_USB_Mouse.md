# TeensyROM USB mouse registers

A USB mouse plugged into the TeensyROM's USB host port is read by the C64 or C128 through eight registers. It is not a 1351: the SID's POT lines are not on the cartridge port, so a program sees the mouse only through a driver that reads these registers. Three programs do, and each is a working example: Minesweeper's `FindMouse` and `ReadMouse` ([`Minesweeper.asm`](../Source/C64/Minesweeper/source/Minesweeper.asm)), the GEOS input driver ([`trmouse128.asm`](../tools/geos/trmouse128.asm)), and the TR menu's USB Mouse Test in Test+Diags ([`MouseTest.asm`](../Source/C64/MouseTest/source/MouseTest.asm)), which shows what each register reports and is the one of the three that finds them at `$DF30`.

The firmware side is [`USBMouse.c`](../Source/Teensy/MinimalBoot/Common/IO_Handlers/USBMouse.c).

## Where the registers are
Three Special IO settings carry them. Each answers at `$DF30`, and also at an older base `B`, where drivers written before `$DF30` look:

| Special IO | `B` |
|:--|:--|
| USB Mouse In | `$DE00` |
| GeoRAM | `$DF00`, beside the [block device](TR_Block_Device.md) |
| REU+USB Mouse/Disk **(TR+ only)** | `$DE00`, beside the block device |
| Multi IO with USB Mouse on | `$DF30`, its own page in the Multi IO layout, without the block device |

The TR menu's Minesweeper starts USB Mouse In, and its GEOS launches start GeoRAM or REU+USB Mouse/Disk. No other Special IO or cartridge type carries the registers.

## Finding them
If `TRM` (`$54 $52 $4D`) is at `$DF33`-`$DF35`, all eight registers start at `$DF30`. Otherwise there is no TeensyROM mouse, or the firmware is older than `$DF30`.

`$DF30`-`$DF37` hold no other device's registers under any of the three, nor in Multi IO, where the mouse has `$DF30`-`$DF37` to itself: beside the REU they repeat its unused registers `$DF10`-`$DF17`, and beside GeoRAM the block device does not answer there. So the probe reads nothing that has a side effect, and nothing else can put `TRM` there.

A driver that also supports older firmware looks at the older base when `$DF33` has no `TRM`:
1. If `TRB` (`$54 $52 $42`) is at `$DF10`-`$DF12`, `B` is `$DF00`. Otherwise `B` is `$DE00`.
2. If `TRM` is at `B+3`-`B+5`, the registers are there. Otherwise there is no TeensyROM mouse.
3. If bit 7 of `B+2` is set, the wheel and the feature byte at `B+6` and `B+7` are there too. Older firmware does not answer at either, so a read there returns whatever the bus last held.

Step 1 uses the block device's ID because the mouse's own can't be trusted at either address alone: beside the REU, `$DF03`-`$DF05` are its address registers, which hold whatever was last written to them, and beside GeoRAM, `$DE03`-`$DE05` are its window. `TRM` answers whether or not a mouse is plugged in; with none, X, Y and the wheel report no movement and the buttons register reads `$80`.

## Registers

| Offset | Name | Reads |
|:--|:--|:--|
| `+0` | X | movement since the last read of `+0`; right is positive |
| `+1` | Y | movement since the last read of `+1`; down is positive |
| `+2` | Buttons | 1 = pressed: bit 0 left, bit 1 right, bit 2 middle; bits 3-6 are any further buttons the mouse has. Bit 7 is always 1 ([Buttons](#buttons)) |
| `+3`-`+5` | ID | `TRM` |
| `+6` | Wheel | notches since the last read of `+6`; away from the user is positive |
| `+7` | Features | `$00` ([Feature byte](#feature-byte)) |

Writes to them do nothing. At the older base beside GeoRAM and the REU, the block device's registers start at `+8`.

## Movement
* X and Y are two's-complement bytes, at most 127 either way. Movement adds up between reads, so a larger one comes over several reads.
* One step is a number of the mouse's USB counts, the USB mouse divider: 1 to 31, set on the Settings menu's User Interface/other page (`g/G`), 4 unless changed. A higher number makes the pointer slower. The speed also depends on the mouse's resolution: its counts per inch divided by 250 gives the divider that matches 4 on a 1000 counts-per-inch mouse.
* A changed divider takes effect when the Special IO next starts, at a program's launch.
* Movement and button presses made before the Special IO started, at the TR menu for instance, are dropped.

## Buttons
* Bit 7 is always 1, so the byte is never 0, even with no mouse plugged in. Mask off bit 7, or mask to the buttons you use, before testing for a press.
* On older firmware bit 7 is an eighth button, 0 unless a mouse with that many buttons has it held. With bit 7 taken, buttons 1 to 7 are reported.

## Wheel
* `+6` is a two's-complement byte of wheel notches, at most 127 either way. Notches add up between reads, as movement does. The divider does not apply: one notch is one count.
* Rolling the wheel away from the user is positive. That is the wheel's physical direction; which way it scrolls is the program's choice.
* It reads 0 with no mouse, or with a mouse that has no wheel. A horizontal wheel is not reported.
* Read it only when bit 7 of `+2` is set.

## Feature byte
* `+7` reads `$00`. Each bit is kept for a later addition, which will set it, so a driver can tell that the addition is there before using it. Ignore bits you don't know.
* Read it only when bit 7 of `+2` is set.

## Touch screen as a trackpad (TR+)
On the TR+, a USB touch screen moves the same registers, so GEOS and other software with a TR mouse driver can use it without a change. It works like a laptop trackpad, relative to wherever the pointer is:
* Drag a finger anywhere on the screen to move the pointer by as much as the finger moved. Touching down doesn't move it, so a drag can start anywhere.
* A quick tap, under a quarter of a second and moving no more than about 6 pixels, is a left click. A quick double tap is a double click.
* To drag with the button held (an icon, a scroll bar), tap, then touch again within 0.3 seconds and drag; letting go releases the button.

A finger's movement is scaled to the picture. With a light pen touch calibration saved (see [TR_Light_Pen.md](TR_Light_Pen.md)), one pixel of finger movement over the picture moves the pointer one pixel; without one, the panel's whole range stands for the visible frame, borders included. The driver keeps its own pointer, so the TR can't put it where the finger is.
