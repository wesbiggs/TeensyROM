# Special IO services: TDrive, SwiftLink and the REU together

Prototype. The Special IO setting picks one IO handler. TDrive, SwiftLink and the REU can run side by side, and the TR+ already has a handler for most of their sets ("TDrive+SwiftLink", "TDrive+REU", "TDrive+Swift+REU"), but each was a separate entry in the a/A list. This branch shows one TDrive entry in that list and adds on/off switches for the three services, so the user picks a set rather than a handler.

## On the settings page

```
  [a/A]Special IO: TDrive+Swift+REU
[h/i/j] TDrive:On   Swift:On   REU:On
```

- **a/A** steps through the list as before. A set of two or more services isn't in the list; stepping from one goes on from its first service.
- **h/i/j** switch TDrive, SwiftLink and the REU. A switch that would give a set the IO map says collides, or one no handler holds, does nothing, and the line shows `--` for it.
- Starting from a Special IO that isn't one of these sets (MIDI, GeoRAM...), a switch replaces it.

The selection is still the one handler number in EEPROM (`eepAdNextIOHndlr`). Existing numbers are kept, so a "TDrive+REU" chosen in an older build reads back as TDrive and REU switched on.

## IO map

Offsets in IO1 ($DE00) and IO2 ($DF00). From `IO_Handlers/IOServices.h`, which the switches check.

| Service | IO1 | IO2 | Also holds |
|---|---|---|---|
| TDrive (KERNAL, TR+) | $DE10-$DE1A mailbox | $DF80-$DFFF window | the bus snoop on every cycle (KERNAL check), DMA for fast LOAD/SAVE |
| TDrive Agent (TR) | $DE08-$DEFF agent code | $DF00-$DF0A mailbox, $DF80-$DFFF window | nothing |
| SwiftLink | $DE00-$DE03 ACIA, $DE07 Turbo232 speed | none | the cycle callback, NMI, RAM2 receive queues |
| REU | none | $DF00-$DF0A registers; $DF0B-$DFFF only repeat them | the bus snoop while a command waits for $FF00 (chained with TDrive's), IRQ, DMA, RAM banks |

The REU's repeats above $DF80 give way to TDrive's window. The bus snoop is one pointer; TDrive owns it and the REU borrows it, and `TDREU_Snoop` (IOH_TDriveREU.c) chains the two.

## Which sets each board has

| Set | TR+ | TR |
|---|---|---|
| TDrive | TDrive KERNAL | the agent |
| SwiftLink | yes | yes |
| REU | yes | no REU |
| TDrive + SwiftLink | TDrive+SwiftLink | fits the map, no handler yet |
| TDrive + REU | TDrive+REU (512 KB) | the agent collides with the REU at $DF00 |
| SwiftLink + REU | SwiftLink+REU (new) | no REU |
| all three | TDrive+Swift+REU | no |

With SwiftLink in the set, its queues take most of RAM2 and the REU gets 128 KB.

## Programs launched from the menu

When the default Special IO holds TDrive, a menu program paired with SwiftLink or the REU runs with its own services plus TDrive, and a SwiftLink program also keeps the default's REU (`IOS_LaunchMask`). One change from before: with "TDrive+REU" as the default, a SwiftLink program now gets TDrive+Swift+REU (128 KB REU) where it used to get TDrive+SwiftLink.

## Not covered yet

- Tested on the host only (`Source/Teensy/tests/io-services.test.js`). Nothing here has run on a TeensyROM.
- The cartridge-style services (GeoRAM, USB mouse, MIDI, the TR+ TDrive Agent) stay separate list entries. Kelly's IO notes list their overlaps with these three (TDrive's mailbox beside the block device ID, TDrive's window over GeoRAM's registers, the agent's mailbox beside the mouse, SwiftLink's ACIA over the mouse).
- A TDrive Agent + SwiftLink handler for the plain TR.
- Composing handlers at run time instead of one handler per set (Kelly's "compose handlers, don't enumerate them").
