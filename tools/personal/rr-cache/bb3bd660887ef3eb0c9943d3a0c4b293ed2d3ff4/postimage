# Special IO: services side by side

Prototype. Special IO is now **On** or **Off**. While it is On, the services picked on the settings page run together, as one handler (Multi IO). The picks are a set in EEPROM, one bit per service, so a new combination needs no new handler.

## On the settings page

```
▐a▌Special IO:On  ▐f▌USB Mouse In:Off
▐b▌      MIDI:Passport/Sent
▐c▌ SwiftLink:On  ▐g▌ Kernal Repl:Off
▐d▌       REU:--  ▐h▌      TDrive:Auto
▐e▌    GeoRAM:--  ▐i▌       Debug:Off

    ▐q▌    USB Keyboard Out: Off
    ▐r▌  Untested IO combos: Hide
  ▐s/S▌        TR+ REU Size: Auto
    ▐t▌          TDrive DMA: Off
    ▐u▌       USB Light Pen: Off
    ▐v▌           TeensyCPU: Off
```

- **a** (or **A**) switches Special IO On or Off. Off runs no Special IO; the rows below turn dark grey but keep their settings, so On brings them back.
- **b-i**, **q**, **t**, **u** and **v** step one row to its next setting: MIDI Off, Datel/Siel, Sequential, Passport/Sent, Namesoft IRQ; SwiftLink Off, On (a terminal), Web (with the browser); the REU Off and On (its size is the saved one, autosize unless set otherwise, so the page names none); TDrive Off, Auto (its KERNAL, or the agent beside Kernal Replace), Agent (always the agent on a C64); the rest Off and On. A setting that can't run beside the rest, or that would leave a set no one has tested while untested sets are hidden, is skipped, and `--` marks a row with no setting but Off that is offered. Each step is saved. While Special IO is Off, b-i, q, r, t, u and v change nothing.
- **u** (USB Light Pen, TR+ only) is Off or On: the light pen job ([TR_Light_Pen.md](TR_Light_Pen.md)) beside the rest of the set. It counts its way to the beam in the cycle callback, which SwiftLink also needs, and reads the USB mouse and touch screen, which the mouse and GeoRAM read too, so it shows `--` beside any of those three. Alone it is tested; beside anything else it is an untested set until one has been run on hardware. Light Pen Setup and the light pen games still start the USB Light Pen handler on its own, for its test registers.
- The services at the top take b-i, down the left column and then the right. j-p are kept for services still to come, so the rows further down start at q.
- **v** (TeensyCPU, TR+ only, experimental) is Off or On. It runs only beside TDrive KERNAL alone: the C64 then runs on the Teensy's 6502 (BasicAccel, IOH_TeensyCPU.c), so it takes the place of the whole set and nothing else can sit beside it. With anything else in the set, or TDrive as the agent, it shows `--`; while it is On, TDrive stays at Auto.
- **r** (Untested IO combos) is Hide or Allow: whether sets that fit but haven't been run on hardware are offered (see Tested sets below). Hide while the set is an untested one clears it.
- On a TR the REU and Kernal Replace always show `--`, and TDrive steps Off, Agent.
- Kernal Replace still loads the file picked with Shift-K below. It and TDrive KERNAL both serve the KERNAL from the bus snoop, so beside Kernal Replace TDrive runs as the agent.
- Debug logs the IO accesses as before and answers none, so it runs beside anything. Its USB MIDI monitor stays off while MIDI is on, since both use the USB MIDI ports.
- **q** (USB Keyboard Out) is Off or On: the C64 types on whatever the TeensyROM's micro-USB port is plugged into ([USB_Keyboard.md](USB_Keyboard.md)). Its registers sit in the REU's repeats, so it goes beside any set, but beside another service it is an untested set until one has been run on hardware. An Arduino IDE build has no keyboard USB type, so there the row shows `--`.

- **t** (TDrive DMA, TR+) is Off or On. On, TDrive (its KERNAL, or the agent) writes each LOAD into C64 RAM by DMA, 2 KB at a time, and SAVE and VERIFY read it the same way. Off, every part goes through the 128-byte window, which is slower but never halts the CPU (a DMA part halts it for about 2.5 ms). It is a cfg bit, kept while TDrive is Off. On a TR the row shows `--`.

The firmware sends the twelve fields (`rsstMultiIO`); the page holds the keys and labels.

## The Special IO list

The a/A list is just None (Off) and Multi IO (On). The other handlers stay in the firmware for programs and launches that ask for them by name (GEOS). TDrive has no Special IO of its own: it runs only as a Multi IO service. The Multi IO bytes carry no layout version of their own: upstream PR 137's `eepSettingsVer` does that once this branch has it, and a release with Multi IO bumps it. Until then, bytes an older layout left are read as nothing picked wherever they hold a bit or value this layout reserves (see below), so they run nothing rather than something else.

A Special IO is saved by its number, so new entries only go at the end of the selectable list. Right after USB Mouse this build holds `IOH_UsbKbd`, the number upstream PR 124 gives USB Keyboard, in every build; it runs as None until that handler comes. Multi IO follows it, so its number stays put when USB Keyboard lands.

## The saved set

Wes's layout (Dec 22 2026). EEPROM 4235-4240 belong to MPE.TRH.

| Address | Name | Bits |
|---|---|---|
| 4241 | `eepAdMultiIOMask1` | $01 MIDI, $02 SwiftLink, $04 REU (TR+), $08 GeoRAM, $10 USB Mouse In, $20 TDrive; $C0 reserved |
| 4242 | `eepAdMultiIOMask2` | $01 Debug, $02 Kernal Replace (TR+), $04 USB Keyboard Out, $10 USB Light Pen (TR+), $20 TeensyCPU (TR+); $08 held for Task Switching (its own branch); $C0 reserved |
| 4243 | `eepAdMultiIOCfg1` | $07 MIDI: 0 Datel/Siel, 1 Sequential, 2 Passport/Sent, 3 Namesoft IRQ, 4-7 reserved. $18 SwiftLink: 0 Turbo/Modem with the browser, $08 no browser, $10/$18 reserved. $E0 TDrive: $20 always use the agent on a C64, $40 TDrive KERNAL by DMA (key t), $80 reserved |
| 4244 | `eepAdMultiIOCfg2` | $0F REU / GeoRAM size: 0 autosize, 7-14 = 128 KB-16 MB (2^(10+value) bytes), 1-6 and 15 unused. $80 untested sets allowed (key r) for now, since the layout gives it no bit yet. $70 reserved |
| 4245 | `eepAdTDriveSD` | $1F device number of the SD unit, 0 automatic or 8-30; $E0 reserved |
| 4246 | `eepAdTDriveUSB` | the same for the USB unit |

In the firmware the two mask bytes are one 16-bit `IOSMask` (`RegMultiIOBits` in Menu_Regs.h) and the two cfg bytes one `IOSCfg` (`RegMultiIOCfgMasks`). The one TDrive bit runs as TDrive KERNAL on a TR+ C64, or as the agent when $20 is set, when Kernal Replace is in the set, on a TR, and in a C128 launch, which sets $20 for that launch (`IOS_Run`, `MultiIOLaunchCfg`). The running set keeps the agent in bit 6, which the stored layout reserves.

SwiftLink without the browser takes a 64 KB queue and refuses ATBROWSE, which leaves the RAM to the REU; with it (and for the SwiftLink Special IO and menu programs) it takes its 320 KB queue and the browser's buffers, as today. 64 KB is a guess, not yet measured. In both cases SwiftLink now reads from the network only what its queue has room for, so a full queue holds the host back instead of dropping bytes. The REU and GeoRAM take the saved size where one is set, never more than the board allows (512 KB here); autosize takes what RAM the rest of the set leaves.

The bytes are always read through `IOS_SavedMask` / `IOS_SavedCfg`: a reserved or unknown bit in the masks, or a set that can't run here, runs nothing; a reserved MIDI type reads as Datel, reserved SwiftLink and TDrive bits are dropped, and an unused size reads as autosize. TDrive's device numbers keep their reserved bits when "U0>" writes a new number.

## What fits

`IO_Handlers/IOServices.h` decides. The settings page, the handler and the host tests all use it.

Possible sets are Wes's IO register compatibility list, as `eepAdMultiIOMask1` values in one table (`IOSPossibleSets`), so the check stays generic:

- Any MIDI + any of {Mouse, TDrive}. The REU shares the IRQ line (MIDI and the REU each clear it without asking the other), so it is out.
- SwiftLink + any of {REU, Mouse, TDrive}.
- Any of {REU, Mouse, TDrive}.
- GeoRAM + the Mouse.

Passport MIDI could sit beside SwiftLink too, but that would need the MIDI type in the check, so it is left out. The second byte's services fit any of these: Debug answers no register, USB Keyboard Out sits in the REU's repeats, and Kernal Replace makes TDrive the agent. The light pen answers no register either, but `IOS_Fits` keeps it from SwiftLink (the cycle callback), the mouse and GeoRAM (the USB mouse and touch screen). TeensyCPU is the exception: it fits only beside TDrive KERNAL alone, and `MultiIO_Remap` then starts `IOH_TeensyCPU` in place of Multi IO, with the descriptor showing Mask2 $20. That set counts as tested, since the TeensyCPU Special IO ran it before Multi IO.

A listed set must also fit the IO map as the handlers answer today (`IOS_Fits` on the running set: no register answered twice, nothing only one service can hold taken twice). The bus snoop (TDrive KERNAL or Kernal Replace owns it, the REU borrows it, `REUSnoopShare.c` chains an owner and the REU), the per-cycle callback and NMI (SwiftLink), the IRQ (MIDI, the REU), the RAM banks and the special button (REU, GeoRAM) and the drive (the two TDrives) each go to one service.

IO map, offsets in IO1 ($DE00) and IO2 ($DF00), following the Multi IO layout (adapted from Kelly's doc):

| Service | IO1 | IO2 |
|---|---|---|
| MIDI | Datel $04-$07, Sequential and Namesoft $00-$03, Passport $08-$09 | none |
| SwiftLink | $00-$03 ACIA, $07 Turbo232 speed | none |
| REU | none | $00-$0A, and repeats of them where nothing else answers |
| GeoRAM | $00-$FF window | $80-$FF page registers |
| USB Mouse | none | $30-$37, ID `TRM` at $33-$35 |
| USB Keyboard Out | none | $0B-$0E ([USB_Keyboard.md](USB_Keyboard.md)), where the REU only repeats |
| Multi IO descriptor | none | $38-$3D, whatever the set (below) |
| Multi IO command mailbox | none | $3E-$3F, whatever the set (below) |
| TDrive KERNAL | $0A-$11 mailbox | $80-$FF window |
| TDrive Agent | $0A-$FF, its code | $40-$47 mailbox, $80-$FF window |
| Kernal Replace, Debug, USB Light Pen | none | none |
| TeensyCPU | none of its own: Multi IO hands the launch to TeensyCPU's handler, which answers TDrive KERNAL's registers and the descriptor | |

Every listed set fits this map. The agent's code is 246 bytes, which fills IO1 from $0A to $FF, so its mailbox sits in unclaimed IO2 at $40-$47, not beside the KERNAL build's. Both mailboxes are 8 registers now: TDrive's own ID bytes are gone.

### The descriptor

Multi IO answers six bytes at IO2 `$DF38-$DF3D` with any set, so a program can tell that Multi IO runs and what it runs (`IOS_DescFill`, `IOS_DescIO2`):

| Address | Holds |
|---|---|
| `$DF38`, `$DF39` | `T`, `R` ($54, $52): Multi IO is in effect |
| `$DF3A` | Mask1, as EEPROM 4241 |
| `$DF3B` | Mask2, as EEPROM 4242 |
| `$DF3C` | Cfg1, as EEPROM 4243 |
| `$DF3D` | Cfg2, as EEPROM 4244 |

The four bytes mirror the set that runs, in the EEPROM's layout, so they match EEPROM 4241-4244 in the usual case. They differ where what runs differs from what is saved: a menu program's own set, a C128 launch without Kernal Replace, and TDrive, where Cfg1 $20 is set when the agent runs and clear when TDrive KERNAL does (so Auto shows which it picked). Writes do nothing.

The descriptor is how C64 code finds TDrive now, in place of its old ID bytes ($D6 $64 at mailbox +9/+10): the KERNAL's mailbox gate and reset hook look for `TR`; the menu's PRG loader and the C128 boot ROM call the agent's INSTALL entry at `$DE16` (`SYS 56854` after a reset) when Mask1 and Cfg1 both have $20; TDrive Config and TDCOPY take the agent's mailbox (`$DF40`) or the KERNAL build's (`$DE0A`) the same way. The agent image (`td_agent.h`) is built here from `Source/C64/TDriveAgent/tdagent.asm` (`tools/build-tdrive-agent.mjs`); the KERNAL patch (`td_kpatch.h`) from `Source/C64/TDriveKernal/tdkernal.asm` (`tools/build-tdrive-kernal.mjs`). `tools/c64/tdrive-kernal-run.test.mjs` runs that patch on the in-repo 6502 with no Commodore ROM: the reset hook, the mailbox gate, the bus scan and the banner. Tests that need VICE or a stock KERNAL stay in teensyrom-tdrive.

In an IO2 page where one service answers (other than the REU, above), Multi IO still goes straight to that service's handler, past one compare for the descriptor's and the mailbox's eight addresses (`IO2Hndlr_MultiIODesc`).

### The command mailbox

Right after the descriptor, two registers let a C64 program send the TR the same two-byte `$64xx` commands it takes over USB serial, USB host serial and TCP, and read the replies (`IO_Handlers/IOMailbox.h`; Travis's layout, Dec 24 2026). Multi IO answers them with any set, as it does the descriptor. They go to the same `ProcessCommand()`: the mailbox is one more `CmdChannel`, so the tokens and the replies are the ones in [ControlComms.md](ControlComms.md), with two-byte tokens and replies low byte first (AckToken $64CC reads $CC, $64).

| Address | Read | Write |
|---|---|---|
| `$DF3E` | status: `$A0` with nothing pending, plus the bits below | any value: clear both directions and the lost bit |
| `$DF3F` | the next reply byte, `$00` when there is none | the next command byte |

| Status bit | Means |
|---|---|
| `$01` | a reply byte is waiting at `$DF3F` |
| `$02` | the command ring is full: wait before writing the next byte |
| `$04` | the TR is working on a command; more of its reply may come |
| `$08` | a byte was lost (a command byte written while full, or a reply byte the C64 didn't read in time) until the next clear |

The top nibble always reads `$A`, so `$DF38`=`T`, `$DF39`=`R` and `$DF3E & $F0 = $A0` tell a program that this build has the mailbox. Each ring holds 127 bytes; the TR polls the mailbox every pass of its main loop and drops a reply byte only after waiting 50 ms for the C64 to make room.

Only `$64xx` tokens are taken: any other byte where a token should start is dropped, so a stray `e` can't reset the EEPROM as it would over USB. Of those, the mailbox passes on what `ProcessCommand()` already answers while a Special IO runs and that makes sense from the C64 itself (`MBX_Allowed`):

| Token | Does |
|---|---|
| `$64EE` ResetC64Token | back to the TR menu, as the menu button does; replies "Reset cmd received" |
| `$6476` VersionInfoToken | replies AckToken, then the build info as text |
| `$6444` LaunchFileToken | replies AckToken; then send the drive type (0 USB, 1 SD, 2 TR) and the path, zero-terminated; AckToken again and the file launches |

Every other token gets FailToken ($9B7F) and "Not from the C64", and whatever was sent after it is dropped: pause (the C64 couldn't un-pause itself), the DMA and REU transfers (into or behind the program asking), and the rest, which answer "Busy!" over USB while a Special IO runs anyway.

A minimal sender and reader. Every command the mailbox takes replies, so wait for the first reply byte before treating a clear busy bit as the end: the TR sets busy only once its main loop has read the first byte.

```
send:   lda $df3e
        and #$02       ; command ring full?
        bne send
        stx $df3f      ; the command byte, from X
        rts

reply:  lda $df3e
        lsr            ; bit 0, a reply byte waiting, into carry
        bcc idle
        lda $df3f      ; the next reply byte: keep it
        jmp reply
idle:   and #$02       ; the busy bit, shifted down one
        bne reply      ; still working: more may come
        rts
```

Each read of `$DF3F` takes a byte, so read it once per byte with `LDA $DF3F`, never with `INC` or another read-modify-write, which reads it twice.

The commands run from Multi IO's polling, after every service's own (`MIO_MboxService`): a launch or a reset frees what the services hold, so nothing of theirs runs after it in that pass. Socket functions and a wider command set can come later through the same two registers.

## Tested sets

What fits is what could run. Only sets someone has run on hardware are offered by default (`IOS_SetStatus`: bit 0 possible, bit 1 tested; `IOS_Allowed`): no service or one, and the sets in `IOSTestedSets` for each board. Debug only logs, so it doesn't count. The TR+ list starts with the three sets TDrive 0.9.0.80/81 shipped as Special IOs of their own: TDrive KERNAL + SwiftLink, TDrive KERNAL + SwiftLink + REU, and TDrive KERNAL + REU. The TR lists single services only. With key r at Allow (`miocAllowUntested`, the top bit of `eepAdMultiIOCfg2`) every possible set is offered. The tested list holds running sets, so TDrive + SwiftLink with TDrive set to Agent is untested. The settings page, the saved set and menu launches all go by it, so a set comes apart only in tested steps (with TDrive + SwiftLink + REU, SwiftLink or the REU goes before TDrive). Add a set to the list once it has run on that board.

## How Multi IO runs

`IO_Handlers/IOH_MultiIO.c`. At start it builds a table of which service answers each IO1 and IO2 register from the same map, then each access goes to that service's own handler: one table read and one call more than the service alone. A page with one service in it goes straight to that service's handler instead, as its own Special IO would (`IOS_Direct`): SwiftLink + REU, for one, runs with no table on either page. With the REU in the set, IO2 goes to the REU's handler first whatever else is there: its eleven registers are answered with no table read, and only the rest of IO2 (its repeats, the mouse, the keyboard, the descriptor, TDrive's window) goes through the table (`IO2Hndlr_MultiIOREUFirst`), as on main, where REU+USB Mouse/Disk answers the mouse from the REU's unused registers. Travis measured the table step at about 28 ns for SwiftLink on one of his machines. GeoRAM's IO2 and the mouse's IO1 always go through the table, since their handlers answer more of the page than the map gives them, and so does every page while Debug is on. With Debug on, a wrapper logs each access after its owner has answered. The cycle callback is SwiftLink's when it is in the set. Init and polling run every service in the set, SwiftLink before the REU, Kernal Replace and TDrive KERNAL last. A set that doesn't fit (an edited EEPROM, another build's bits) runs nothing and says so on the serial log.

## GEOS

GEOS 64 and GEOS 128 start with the REU on a TR+, as "REU+USB Mouse/Disk", and with GeoRAM on a TR (`GeosIOHandler`), whatever Special IO is set to. They are the only users of the TR block device, which stays in those two handlers.

## Programs launched from the menu

Menu entries that need a Special IO name a set (`MIO_SwiftLink`, `MIO_MIDIDatel`, `MIO_REU`, `MIO_TDrive`, `MIO_SwiftLinkTDrive` and so on in Menu_Regs.h) and run as Multi IO with it. Each set is one row of `IOSMenuSets` in IOServices.h: its own services and cfg, whether it also has TDrive (CCGMS, TDrive Config; run as the saved cfg says), and what it takes from the default set while Special IO is On. Sets that play well with others keep the default's TDrive, Kernal Replace and Debug, and a terminal the default's REU too, if that still fits; the REU tests take nothing and run exactly their set. A program's own TDrive replaces the default's, and TDrive Config runs the default set as it is when that holds TDrive. When the merge isn't allowed (it doesn't fit, or it is untested while those are hidden), the program's own set runs alone, or without its TDrive if that pair isn't tested either (CCGMS on the TR) (`IOS_LaunchSet`, called from `MultiIO_Remap`). A C128 launch leaves Kernal Replace out and runs TDrive as the agent, beside the rest of the set (`MultiIOLaunchCfg`).

## Not covered yet

- The cartridge services stay separate.
