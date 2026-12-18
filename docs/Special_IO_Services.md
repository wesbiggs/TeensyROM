# Special IO: services side by side

Prototype. Special IO is now **On** or **Off**. While it is On, the services picked on the settings page run together, as one handler (Multi IO). The picks are a set in EEPROM, one bit per service, so a new combination needs no new handler.

## On the settings page

```
▐a▌Special IO:On   ▐o▌  USB Mouse:Off
▐h▌      MIDI:Passport/Sent
▐i▌ SwiftLink:On   ▐l▌Kernal Repl:Off
▐j▌       REU:--   ▐m▌     TDrive:KERNAL
▐k▌    GeoRAM:--   ▐n▌      Debug:Off
```

- **a** (or **A**) switches Special IO On or Off. Off runs no Special IO; the rows below turn dark grey but keep their settings, so On brings them back.
- **h-o** step one row to its next setting: MIDI Off, Datel/Siel, Sequential, Passport/Sent, Namesoft IRQ; SwiftLink Off, On (a terminal), Web (with the browser); the REU Off and On (it takes what RAM the rest of the set leaves, up to 512 KB, so the page names no size); TDrive Off, KERNAL, Agent; the rest Off and On. A setting that can't run beside the rest, or that would leave a set no one has tested while untested sets are hidden, is skipped, and `--` marks a row with no setting but Off that is offered. Each step is saved. While Special IO is Off, h-p change nothing.
- **p** (Untested IO combos, under User Interface) is Hide or Allow: whether sets that fit but haven't been run on hardware are offered (see Tested sets below). Hide while the set is an untested one clears it.
- On a TR the REU, Kernal Replace and TDrive KERNAL always show `--`, and TDrive steps Off, Agent.
- Kernal Replace still loads the file picked with Shift-K below. It and TDrive KERNAL both serve the KERNAL from the bus snoop, so only one of them can be on.
- Debug logs the IO accesses as before and answers none, so it runs beside anything. Its USB MIDI monitor stays off while MIDI is on, since both use the USB MIDI ports.

The firmware sends the ten fields (`rsstMultiIO`); the page holds the keys and labels.

## The Special IO list

The a/A list is just None (Off) and Multi IO (On). The other handlers stay in the firmware for programs and launches that ask for them by name (GEOS, the C128 launch). Settings saved by an earlier build aren't carried over: on the first start after the update, Special IO is Off and the set is empty (`MultiIOResetEEPROM`).

A Special IO is saved by its number, so new entries only go at the end of the selectable list. Right after USB Mouse this build holds `IOH_UsbKbd`, the number upstream PR 124 gives USB Keyboard, in every build; it runs as None until that handler comes. TDrive, TDrive Agent and Multi IO follow it, so their numbers stay put when USB Keyboard lands. The Multi IO builds before this one had them one earlier, and the move above shifts a setting they saved. Their set starts empty once, since its old bytes sit in MPE.TRH's range.

## The saved set

`RegMultiIOBits` in Menu_Regs.h, low byte in `eepAdMultiIOMask` (EEPROM 4241), high byte in `eepAdMultiIOMask2` (4244):

| Bit | Service | Boards | Key |
|---|---|---|---|
| 0 | MIDI, of the type in the config byte | TR, TR+ | h |
| 1 | SwiftLink / Turbo232: On is a terminal, Web adds the browser | TR, TR+ | i |
| 2 | REU, up to 512 KB of what the set leaves | TR+ | j |
| 3 | GeoRAM | TR, TR+ | k |
| 4 | USB Mouse, without the TR block device | TR, TR+ | o |
| 5 | TDrive KERNAL | TR+ | m |
| 6 | TDrive Agent | TR, TR+ | m |
| 7 | Kernal Replace | TR+ | l |
| 8 | Debug | TR, TR+ | n |

`eepAdMultiIOCfg` (4242) holds the MIDI type in bits 0-1 and, in bit 2 (`miocSwiftWeb`), whether SwiftLink has the browser. With it (Web, and the SwiftLink Special IO and menu programs) SwiftLink takes its 320 KB queue and the browser's link and history buffers, as today; without it (On) it takes a 64 KB queue and refuses ATBROWSE, which leaves the RAM to the REU. 64 KB is a guess, not yet measured; in both cases SwiftLink now reads from the network only what its queue has room for, so a full queue holds the host back instead of dropping bytes. `eepAdMultiIOVer` (4243) marks which layout the bytes are in (version 4); any other value resets them once, as above. Upstream resets every setting for a change like this by bumping `eepSettingsVer` (PR 137); this branch doesn't have that split yet, so once it does, a release with Multi IO bumps `eepSettingsVer` and the Multi IO reset goes. The bytes are always read through `IOS_SavedMask` / `IOS_SavedCfg`, so bytes that were never written, or a set that can't run on this board, run nothing. They sit past 4235-4240, where the MPE.TRH extension keeps its desktop settings, and so do TDrive's two device numbers (`eepAdTDriveDevs`, 4245-4246).

## What fits

`IO_Handlers/IOServices.h` decides, from an IO map and a list of things only one service can hold. The settings page, the handler and the host tests all use it.

IO map, offsets in IO1 ($DE00) and IO2 ($DF00):

| Service | IO1 | IO2 |
|---|---|---|
| MIDI | Datel $04-$07, Sequential and Namesoft $00-$03, Passport $08-$09 | none |
| SwiftLink | $00-$03 ACIA, $07 Turbo232 speed | none |
| REU | none | $00-$0A, and repeats of them where nothing else answers |
| GeoRAM | $00-$FF window | $80-$FF page registers |
| USB Mouse | $00-$05 when the REU or the agent holds low IO2 | otherwise $00-$05, and the block device's ID at $10-$12 so drivers find the mouse there |
| TDrive KERNAL | $10-$1A mailbox | $80-$FF window |
| TDrive Agent | $08-$FF | $00-$0A mailbox, $80-$FF window |
| Kernal Replace, Debug | none | none |

Held by one service only: the bus snoop (TDrive KERNAL or Kernal Replace owns it, the REU borrows it, and an owner and the REU are chained in `REUSnoopShare.c`), the per-cycle callback and NMI (SwiftLink), the IRQ (MIDI and the REU each clear it without asking the other), the RAM banks and the special button (REU, GeoRAM), and the drive (the two TDrives).

What that gives:

- MIDI beside SwiftLink only as Passport.
- MIDI and the REU never together.
- The REU or GeoRAM, not both. GeoRAM fills IO1, so it fits only with the mouse, Kernal Replace and Debug.
- The REU with the mouse only when nothing else is in IO1 $00-$05, so REU + mouse + TDrive KERNAL fits, but not with SwiftLink.
- The agent with the mouse, but not with the REU.
- TDrive KERNAL + SwiftLink + REU, and Kernal Replace + SwiftLink + REU.

## Tested sets

What fits is what could run. Only sets someone has run on hardware are offered by default (`IOS_SetStatus`: bit 0 possible, bit 1 tested; `IOS_Allowed`): no service or one, and the sets in `IOSTestedSets` for each board. Debug only logs, so it doesn't count. The TR+ list starts with the three sets TDrive 0.9.0.80/81 shipped as Special IOs of their own: TDrive KERNAL + SwiftLink, TDrive KERNAL + SwiftLink + REU, and TDrive KERNAL + REU. The TR lists single services only. With key p at Allow (`miocAllowUntested`, cfg bit 7) every set that fits is offered. The settings page, the saved set and menu launches all go by it, so a set comes apart only in tested steps (with TDrive KERNAL + SwiftLink + REU, SwiftLink or the REU goes before TDrive). Add a set to the list once it has run on that board.

## How Multi IO runs

`IO_Handlers/IOH_MultiIO.c`. At start it builds a table of which service answers each IO1 and IO2 register from the same map, then each access goes to that service's own handler: one table read and one call more than the service alone. A page with one service in it goes straight to that service's handler instead, as its own Special IO would (`IOS_Direct`): SwiftLink + REU, for one, runs with no table on either page. GeoRAM's IO2 and the mouse's IO1 always go through the table, since their handlers answer more of the page than the map gives them, and so does every page while Debug is on. With Debug on, a wrapper logs each access after its owner has answered. The cycle callback is SwiftLink's when it is in the set. Init and polling run every service in the set, SwiftLink before the REU, Kernal Replace and TDrive KERNAL last. A set that doesn't fit (an edited EEPROM, another build's bits) runs nothing and says so on the serial log.

## GEOS

GEOS 64 and GEOS 128 start with the REU on a TR+, as "REU+USB Mouse/Disk", and with GeoRAM on a TR (`GeosIOHandler`), whatever Special IO is set to. They are the only users of the TR block device, which stays in those two handlers.

## Programs launched from the menu

Menu entries that need a Special IO name a set (`MIO_SwiftLink`, `MIO_MIDIDatel`, `MIO_REU`, `MIO_TDrive`, `MIO_SwiftLinkTDrive` and so on in Menu_Regs.h) and run as Multi IO with it. Each set is one row of `IOSMenuSets` in IOServices.h: its own services and cfg, whether it also has the board's TDrive (CCGMS, TDrive Config), and what it takes from the default set while Special IO is On. Sets that play well with others keep the default's TDrive, Kernal Replace and Debug, and a terminal the default's REU too, if that still fits; the REU tests take nothing and run exactly their set. A program's own TDrive replaces the default's, and TDrive Config runs the default set as it is when that holds TDrive. When the merge isn't allowed (it doesn't fit, or it is untested while those are hidden), the program's own set runs alone, or without its TDrive if that pair isn't tested either (CCGMS on the TR) (`IOS_LaunchSet`, called from `TDriveSwift_Remap`). A C128 launch leaves Kernal Replace out.

## Not covered yet

- The cartridge services stay separate.
