# Multi IO: running Special IO services side by side

Prototype. The Special IO setting picks one IO handler. This branch adds one more entry, **Multi IO**, which runs a set of services together. The set is a byte in EEPROM, one bit per service, so a new combination needs no new handler.

## The saved set

`eepAdMultiIOMask` (EEPROM 4237), `RegMultiIOBits` in Menu_Regs.h:

| Bit | Service | Boards | Key |
|---|---|---|---|
| 0 | MIDI, of the type in the config byte | TR, TR+ | h |
| 1 | SwiftLink / Turbo232 | TR, TR+ | i |
| 2 | REU | TR+ | j |
| 3 | GeoRAM | TR | k |
| 4 | USB Mouse, without the TR block device | TR, TR+ | l |
| 5 | TDrive KERNAL | TR+ | m |
| 6 | TDrive Agent (never with TDrive KERNAL) | TR, TR+ | n |
| 7 | reserved | | |

`eepAdMultiIOCfg` (EEPROM 4238) holds the MIDI type in bits 0-1 (`RegMultiIOCfgMasks`): Datel/Siel, Sequential, Passport, Namesoft IRQ. The type decides which IO1 registers MIDI answers, and so what it can sit beside. The other six bits are free for later settings.

Both bytes sit in EEPROM space that older builds set to 0, so there is no EEPROM version bump: an empty set and Datel. They are read through `IOS_SavedMask` / `IOS_SavedCfg` all the same, so a byte that was never written (0xff) or a set that can't run on this board runs nothing.

On the first start after an update, `MultiIOMigrateEEPROM()` (run once, marked by `eepAdMultiIOVer`, EEPROM 4239) moves the saved Special IO over (`IOS_MigrateIOH`). TDrive 0.9.0.80/81 had TDrive+SwiftLink, TDrive+SwiftLink+REU, TDrive+REU and TDrive Agent after TDrive in the TR+ list, where this build has TDrive Agent, Multi IO, TeensyROM and the first freezer. Read as they were, those numbers would start the wrong handler. The three combinations become the Multi IO sets with the same services, TDrive Agent keeps its entry, and any other number past the list falls back to None.

## On the settings page

```
  [a/A]Special IO: Multi IO
 [h]      MIDI:Off [l]    USB Mouse:Off
 [i] SwiftLink:On  [m]TDrive KERNAL:On
 [j]       REU:On  [n] TDrive Agent:Off
 [k]    GeoRAM:--  [o]MIDI:Datel/Siel
```

- **h-n** switch one service. Switching one on only works when the set still fits; `--` marks a service that can't be added to the set as it stands. Switching on one TDrive switches the other off.
- **o** steps the MIDI type to the next one that fits the set.
- Any switch saves the set and selects Multi IO.
- **a/A** steps through the list as before, without the two TDrive entries (TDrive, TDrive Agent). They stay in the firmware to run TDrive alone (TDrive Config, the C128 launch). The combined handlers (TDrive+SwiftLink, TDrive+REU, TDrive+Swift+REU) are gone: Multi IO runs those sets. Only the code that lets TDrive KERNAL and the REU share the bus snoop stays, in IOH_TDriveREU.c.

The firmware sends the states and the MIDI type as eight fields (`rsstMultiIO`); the page holds the keys and labels.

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

Held by one service only: the bus snoop (TDrive KERNAL owns it, the REU borrows it, and the two are chained), the per-cycle callback and NMI (SwiftLink), the IRQ (MIDI and the REU each clear it without asking the other), the RAM banks and the special button (REU, GeoRAM), and the drive (the two TDrives).

What that gives:

- MIDI beside SwiftLink only as Passport.
- MIDI and the REU never together.
- GeoRAM only on the TR, where it fits only with the mouse. The TR+ uses the REU instead, so its Special IO list leaves the GeoRAM entry out too (`IOS_InList`).
- The REU with the mouse only when nothing else is in IO1 $00-$05, so REU + mouse + TDrive KERNAL fits, but not with SwiftLink.
- The agent with the mouse, but not with the REU.

The mouse in Multi IO carries no block device: only GEOS uses that, and GEOS starts with a handler of its own ("REU+USB Mouse/Disk" or GeoRAM) that has it. Without the block device's registers and window the mouse fits beside TDrive KERNAL's mailbox and the agent.
- TDrive KERNAL + SwiftLink + REU fits, as before.

## How Multi IO runs

`IO_Handlers/IOH_MultiIO.c`. At start it builds a table of which service answers each IO1 and IO2 register from the same map, then each access goes to that service's own handler: one table read and one call more than the service alone. The cycle callback is SwiftLink's when it is in the set. Init and polling run every service in the set, SwiftLink before the REU and TDrive KERNAL last, as in the combined TDrive handlers. A set that doesn't fit (an edited EEPROM, another build's bits) runs nothing and says so on the serial log.

## GEOS

GEOS 64 and GEOS 128 start with the REU on a TR+, as "REU+USB Mouse/Disk", whatever Special IO is set to, and with GeoRAM on a TR (`GeosIOHandler`).

## Programs launched from the menu

When the default holds TDrive (a Multi IO set with either TDrive, or a TDrive handler from an older build), a menu program paired with SwiftLink, MIDI, the REU, GeoRAM or the mouse runs as Multi IO with its own services plus the default's TDrive, and a SwiftLink program also keeps the default's REU, if that set fits (`IOS_LaunchMask`, `TDriveSwift_Remap`). Otherwise it runs as it asks.

## Not covered yet

- Tested on the host only (`Source/Teensy/tests/io-services.test.js`) and built for both boards in CI. Nothing here has run on a TeensyROM; the extra table read in the IO handlers needs checking against the bus timing.
- The cartridge services stay separate list entries.
- Removing the three combined handlers renumbers the Special IO entries after IOH_TDrive, so a selection saved by an earlier TDrive build past that point may come back as a different entry; pick it again in Settings.
