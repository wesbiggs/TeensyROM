# Task Switching: snapshots of a running program (TR+)

Prototype, not yet run on hardware. With **Task Switching** on, pressing the TR button saves the running program to the SD card before the menu comes back. Picking that snapshot in the menu later puts the program back exactly where it was, without a freezer cartridge.

## Using it

1. Settings (F8), page 2 (TeensyROM General): with Special IO On, press **r** to set Task Switching On. It's a Multi IO service like Debug: it answers no IO register, so it runs beside any set and leaves a tested set tested. On a TR it shows `--`.
2. Launch a program from the menu as usual (a PRG, or a program from a disk image). Task Switching starts watching from the launch.
3. Press the TR button. The firmware freezes the program, writes `SD:/Snapshots/<program name> NN.trs` (about 67 KB) and resets into the menu, which opens on the snapshots folder.
4. In the menu, **Shift+RUN/STOP** lists the snapshots from any source (the folder is made if it's missing). **Return** on one restores it; the item type column shows `Snp`. The browser, hot keys, autolaunch and the host app can open a `.trs` too, since it is an ordinary file type.

If the freeze or the save fails, the menu comes back as for any button press and the serial log says why. A failed save leaves no partial file.

## Limits

- **Trigger:** the TR's own button only. The C64's reset switch can't be used, since a reset wipes the CPU registers before the TR can act and the KERNAL then clears $0002-$03FF and the screen. The external reset detect still returns to the menu without a snapshot. The TR+ light pen swipe isn't wired in on this branch.
- **Programs:** PRG launches (and programs loaded from a disk image) running under Multi IO in C64 mode, C128 in C64 mode included. Cartridge images are not covered: their bank registers and RAM live in their handlers, and the freeze needs the ROMH area. Native C128 mode is not covered.
- **What comes back approximately:** the SID registers come back but not each voice's oscillator and envelope position, so a note may restart. CIA timers come back at the count they had when read, a few cycles after the freeze. The raster line differs, so a raster split can flicker for a frame. Interrupts that were pending at the freeze are lost, as with any freezer.
- **Registers the C64 can't read back** (the raster compare, the SID, CIA timer latches, interrupt masks and TOD alarms) are taken from the bus while Task Switching runs, starting from what the KERNAL's I/O init leaves. They are right only if the service was on when the program was launched.
- **The REU's contents are not saved**, so a program that keeps data in the REU (Quest for the King's cache, say) won't resume correctly. Open TDrive files are lost; a program frozen mid-load won't finish that load. TDrive mounts its remembered image at the restore's launch.
- **The restore runs the snapshot's Special IO settings**: Multi IO with the set and cfg the program ran (MIDI type, REU size and the rest) and TDrive's device numbers, even when Special IO is now Off or set otherwise. Nothing is written to the EEPROM; back in the menu, the settings saved there run again. A set this firmware can't run is refused with a message. Snapshots made before the device numbers were recorded keep the current numbers. A PAL snapshot won't restore on an NTSC machine, or the other way round.
- If the program holds /NMI low (a CIA2 or SwiftLink interrupt it never acknowledged), the freeze can't happen and nothing is saved.

## How it works

`Source/Teensy/MinimalBoot/Common/IO_Handlers/TaskSwitchCore.h` holds the parts with no Teensy dependencies; `TaskSwitch.c` runs them.

### The freeze

The same sequence as the freezer cartridges' (`CycleHndlr_RetroReplay`, after [Gideon's "Safely freezing the C64"](https://codebase64.com/lib/exe/fetch.php?media=base:safely_freezing_the_c64.pdf)): the TR asserts /NMI on a read cycle and counts writes in a row. Only the CPU's interrupt sequence writes three times in a row (JSR and the read-modify-write instructions write twice), and those writes are PCH, PCL and P at $0100+SP, so the bus alone gives the return address, the flags and the stack pointer. On the third, /GAME goes low (Ultimax) and the vector is read from the TR.

The freeze snoop takes `fBusSnoop` for this (`TS_FreezeSnoop`), passing every cycle to the snoop it replaced (TDrive KERNAL, Kernal Replace, the REU's share) until the pushes are done, so the program keeps its KERNAL up to the interrupt. `HIROM_Image` points at a 256-byte stub mirrored over $E000-$FFFF, served by the ISR's usual ROMH path.

The stub never pushes. It stores A, X, Y, $00 and $01 to IO2 $DF3E (which the freeze snoop takes, so no handler answers), maps all RAM in ($01 bits 0-2 = %100), signals and spins on a byte of the image. The TR holds the CPU by DMA (`HoldC64`), turns Ultimax off and reads the 64 KB in 4 KB transfers under the same hold (`HeldDMA`), writing each to the file, then turns Ultimax on, where IO is always mapped, and reads colour RAM, the VIC (not $D01E/$D01F, which clear on read) and the CIAs (not $DC0D/$DD0D, which acknowledge on read; TOD tenths are read again to unlatch it). Then the C64 is held in reset and the menu path carries on.

An IRQ that takes the vector just before the NMI does is handled too: the NMI then runs a second interrupt sequence inside the stub, the captures start again, and the first frame is kept (`tsfReentered`).

### The shadow

While Task Switching is in the running set, `TS_LateSnoop` takes the late snoop slot (`fBusSnoopLate`, after the handlers) and records CPU writes to $D000-$D7FF and $DC00-$DDFF, folded onto the chips' mirrors: `$D011`/`$D012` as written (the raster compare), `$D400-$D418`, the CIA timer latches, interrupt masks (set and clear bits) and TOD alarm writes (CRB bit 7 set). A host's sample store watch, the slot's other user, moves to the slot after it.

### The restore

A `.trs` launch is turned into an ordinary PRG launch of an 18-byte loader (`10 SYS 2061` then `SEI` / `JMP *`), so the menu's PRG start sets up the IO handler, its bus snoop and TDrive exactly as for any program. For that launch, `TDriveSwift_Remap` returns Multi IO with the snapshot's running set and cfg (`TS_RestoreSet`) and `TD_LoadDevices` takes its device numbers (`TS_RestoreDevices`), until `MultiIOLoadSaved` runs back in the menu. When the handler swap is done (`TS_Poll`, from `loop()` while a restore waits), the loader is frozen like any program, then with the CPU held: the 64 KB with Ultimax off; colour RAM and the IO with Ultimax on (`TS_IORestore`). Timers are stopped, loaded with their saved count by force load, given their real latch, and started last after the interrupt masks. TOD hours go in first and tenths last; 12 goes in with AM/PM inverted, as a 6526 flips it. Then the stub's last instructions are patched with the snapshot's SP, port and registers, and it runs `LDX #sp / TXS / LDA #ddr / STA $00 / LDA #port / STA $01 / LDA #a / LDX #x / LDY #y / RTI`. The RTI pulls the frame the snapshot's own freeze pushed, which is in the restored RAM, and the freeze snoop turns Ultimax off on the RTI's last stack read, before the CPU fetches from the restored PC, then puts the program's snoop back. A KERNAL snoop is told where $01 left HIRAM, since it saw none of the stub's writes.

### The file

Little-endian, `TS_FileSize` bytes:

| Offset | Size | Holds |
|---|---|---|
| 0 | 64 | `TSSnapHeader`: `TRSNAP`, version 1, PAL/NTSC and C128 bits, flags, A X Y SP P PC $00 $01, the running Multi IO set and cfg, RTC time, the launched name, TDrive's SD and USB device numbers (flag `tsfDevices`) |
| 64 | 65536 | RAM |
| 65600 | 1024 | colour RAM, low nibbles |
| 66624 | `sizeof(TSSnapIO)` | the VIC and CIAs as read, then the shadow |

### Tests

`Source/Teensy/tests/task-switch.test.js` builds `task_switch_harness.cpp`: a 6510 model with every bus cycle of the opcodes the stub and the test programs use. It freezes a program with JSRs and INCs at each of 80 starting cycles and checks the frame and registers against the CPU's state when it took the interrupt; restores 20 of those snapshots over the loader and checks that the program resumes with the same registers, flags, port and memory, out of Ultimax before its first fetch; runs the IRQ-then-NMI case; and checks the shadow, the restore's write order and the file names.
