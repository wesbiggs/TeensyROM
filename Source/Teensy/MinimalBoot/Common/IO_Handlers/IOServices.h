// SPDX-License-Identifier: MIT
// The "Multi IO" Special IO: the services the TeensyROM emulates beside the menu (MIDI, SwiftLink, the REU, GeoRAM, Kernal
// Replace, TDrive, Debug, the USB mouse), run together as one set. With None it is all the Special IO list holds, so the settings
// page shows it as Special IO On / Off (key a), and keys h-p set each service. The set is two bytes in EEPROM (eepAdMultiIOMask
// and eepAdMultiIOMask2, RegMultiIOBits in Menu_Regs.h), its settings a third (eepAdMultiIOCfg: the MIDI type,
// whether SwiftLink has the browser, whether untested sets are allowed).
//
// This file is the IO map that decides which sets can run: which IO1 / IO2 registers each service answers, and what else only
// one service can hold (the bus snoop, the cycle hook, the interrupt lines, the RAM banks). IOS_Map() also builds the table the
// handler dispatches from (IOH_MultiIO.c), so the settings page and the handler can't disagree about what fits.
//
// No Teensy dependencies: tests/io_services_harness.cpp builds it on the host after the same Menu_Regs.h.
// Needs Menu_Regs.h (enumIOHandlers, enumMenuMIOSets, RegMultiIOBits, RegMultiIOCfgMasks, RegMultiIORows) and the board flags
// (Common_Defs.h) first. Full build only.

#ifndef IOSERVICES_H
#define IOSERVICES_H

#include <stdint.h>

#ifndef PROGMEM   // the host tests
   #define PROGMEM
#endif

typedef uint16_t IOSMask;      // RegMultiIOBits

#define IOS_NumServices 9      // RegMultiIOBits bits 0-8
#define IOS_Free        0xFF   // IOS_Map(): no service answers this register

// The services this board can run: the REU, Kernal Replace and TDrive KERNAL need the TR+. GeoRAM needs no DMA, so it runs on
// both; the TR+ still gives GEOS the REU (GeosIOHandler).
static const IOSMask IOS_BoardBits = mioMIDI | mioSwiftLink | mioGeoRAM | mioUSBMouse | mioDebug
#ifdef Fab04_REU
   | mioREU
#endif
#ifdef Fab04_KernalReplace
   | mioKernalReplace
#endif
#ifdef Fab04_TDrive
   | mioTDriveKernal
#endif
#ifdef TDrive_Agent
   | mioTDriveAgent
#endif
   ;

#define IOS_TDriveBits   (mioTDriveKernal | mioTDriveAgent)
#define IOS_SavedCfgBits (miocMIDITypeMask | miocSwiftWeb | miocAllowUntested)

// The running set: what "Multi IO" runs, or will run when the menu starts a program (TDriveSwift_Remap, IOH_MultiIO.c). In the
// menu it is the saved set (InitHndlr_TeensyROM, MultiIOChange). MultiIOLaunchDrop: services the next launch leaves out of the
// saved set (Kernal Replace for a C128 launch, C128Prg.ino); MultiIOLoadSaved clears it.
volatile IOSMask MultiIOMask = 0;
volatile uint8_t MultiIOCfg  = 0;
volatile IOSMask MultiIOLaunchDrop = 0;

// ---- What only one service can hold ----------------------------------------------------------------------------------------
// The bus snoop (fBusSnoop) is one pointer: TDrive KERNAL and Kernal Replace each own it on every cycle (both are KernalCheck,
// serving a different image); the REU only borrows it while a command waits for a store to $FF00, and REUSnoopShare.c chains the
// two (IO2Hndlr_SnoopREU), so an owner and a borrower can share it but two of either can't. The cycle callback is one slot. The
// IRQ line is shared on a real C64, but MIDI and the REU each clear it without asking the other, so they are kept apart. The REU
// and GeoRAM each take the RAM banks (AllocRAMBanks) and the special button (save to SD). The two TDrives run the same drive.
// Debug holds nothing: it logs the IO accesses as they go by (IOH_MultiIO.c) and answers none of them.
enum enumIOSResource
{
   IOSR_SnoopOwner   = 0x01,
   IOSR_SnoopBorrow  = 0x02,
   IOSR_CycleHook    = 0x04,
   IOSR_NMI          = 0x08,
   IOSR_IRQ          = 0x10,
   IOSR_RAMBanks     = 0x20,
   IOSR_Drive        = 0x40,
};

// A page (IO1 or IO2) with one service in it can go straight to that service's own handler, without the table read and second
// call (IOS_Direct, InitHndlr_MultiIO), if that handler answers only its own registers in that page, or answers the rest as the
// service's own Special IO always has. MIDI drives 0 on reads of the IO1 registers that aren't its type's, as the MIDI Special
// IOs do. GeoRAM's IO2 handler also serves the TR page below $80 (mouse and block device), and the mouse's would answer its ID
// in IO1, so those two pages go through the table.
enum enumIOSDirect
{
   IOSD_IO1 = 0x01,
   IOSD_IO2 = 0x02,
};

struct stcIOSService
{
   const char *Label;      // for the serial log
   uint8_t     Resources;  // enumIOSResource
   uint8_t     Direct;     // enumIOSDirect
};

static const stcIOSService IOSServices[IOS_NumServices] =   // in RegMultiIOBits order
{
   { "MIDI",           IOSR_IRQ,                                      IOSD_IO1 },
   { "SwiftLink",      IOSR_CycleHook | IOSR_NMI,                     IOSD_IO1 },
   { "REU",            IOSR_SnoopBorrow | IOSR_IRQ | IOSR_RAMBanks,   IOSD_IO2 },
   { "GeoRAM",         IOSR_RAMBanks,                                 IOSD_IO1 },
   { "USB Mouse",      0,                                             IOSD_IO2 },
   { "TDrive KERNAL",  IOSR_SnoopOwner | IOSR_Drive,                  IOSD_IO1 | IOSD_IO2 },
   { "TDrive Agent",   IOSR_Drive,                                    IOSD_IO1 | IOSD_IO2 },
   { "Kernal Replace", IOSR_SnoopOwner,                               0 },
   { "Debug",          0,                                             0 },
};

// ---- The IO map ------------------------------------------------------------------------------------------------------------
// Offsets into IO1 ($DE00) and IO2 ($DF00):
//   MIDI       IO1 $04-$07 Datel, $00-$03 Sequential and Namesoft, $08-$09 Passport (IOH_MIDI.c)
//   SwiftLink  IO1 $00-$03 ACIA, $07 Turbo232 enhanced speed (IOH_Swiftlink.c)
//   REU        IO2 $00-$0A registers; $0B-$FF only repeat them (a 1764/1750 decodes 5 address lines), so others may take them
//   GeoRAM     IO1 $00-$FF the 256-byte window, IO2 $80-$FF the page registers (IOH_GeoRAM.c)
//   USB Mouse  the mouse alone, without the block device (MIO_MouseIO): $00-$05. In IO2, as with GeoRAM, with the block device's
//              ID at $10-$12 too, which drivers read at $DF10 to find the mouse there; in IO1, as the "USB Mouse" Special IO has it,
//              when the REU or the agent holds the low half of IO2 (docs/TR_USB_Mouse.md).
//   TDrive K.  IO1 $10-$1A mailbox (TD_MboxBase), IO2 $80-$FF window (VIO_WIN_OFS) (IOH_TDrive.c)
//   Agent      IO1 $08-$FF the agent, IO2 $00-$0A mailbox, $80-$FF window (IOH_TDriveAgent.c)
//   Kernal R.  none: it answers the KERNAL ROM's reads through the bus snoop (IOH_KernalReplace.c)
//   Debug      none
static inline bool IOS_MouseInIO1(IOSMask Mask) { return (Mask & (mioREU | mioTDriveAgent)) != 0; }

static inline bool IOS_Take(uint8_t *Own, uint8_t Lo, uint8_t Hi, uint8_t s)
{
   bool Ok = true;
   for (uint16_t a = Lo; a <= Hi; a++)
   {
      if (Own[a] != IOS_Free && Own[a] != s) Ok = false;
      else Own[a] = s;
   }
   return Ok;
}

// Fills Own1 / Own2 (256 bytes each) with the bit number of the service that answers each IO1 / IO2 register, IOS_Free where
// none does. False when two services in Mask want the same register (the tables then keep the first claim).
static inline bool IOS_Map(IOSMask Mask, uint8_t Cfg, uint8_t *Own1, uint8_t *Own2)
{
   for (uint16_t a = 0; a < 256; a++) Own1[a] = Own2[a] = IOS_Free;
   bool Ok = true;
   if (Mask & mioMIDI)
   {
      switch (Cfg & miocMIDITypeMask)
      {
         case miocMIDIDatel:    Ok &= IOS_Take(Own1, 0x04, 0x07, 0); break;
         case miocMIDIPassport: Ok &= IOS_Take(Own1, 0x08, 0x09, 0); break;
         default:               Ok &= IOS_Take(Own1, 0x00, 0x03, 0); break;   // Sequential, Namesoft IRQ
      }
   }
   if (Mask & mioSwiftLink)
   {
      Ok &= IOS_Take(Own1, 0x00, 0x03, 1);
      Ok &= IOS_Take(Own1, 0x07, 0x07, 1);
   }
   if (Mask & mioREU) Ok &= IOS_Take(Own2, 0x00, 0x0A, 2);
   if (Mask & mioGeoRAM)
   {
      Ok &= IOS_Take(Own1, 0x00, 0xFF, 3);
      Ok &= IOS_Take(Own2, 0x80, 0xFF, 3);
   }
   if (Mask & mioUSBMouse)
   {
      const bool InIO1 = IOS_MouseInIO1(Mask);
      Ok &= IOS_Take(InIO1 ? Own1 : Own2, 0x00, 0x05, 4);
      if (!InIO1) Ok &= IOS_Take(Own2, 0x10, 0x12, 4);   // the ID that says the mouse is at $DF00
   }
   if (Mask & mioTDriveKernal)
   {
      Ok &= IOS_Take(Own1, 0x10, 0x1A, 5);
      Ok &= IOS_Take(Own2, 0x80, 0xFF, 5);
   }
   if (Mask & mioTDriveAgent)
   {
      Ok &= IOS_Take(Own1, 0x08, 0xFF, 6);
      Ok &= IOS_Take(Own2, 0x00, 0x0A, 6);
      Ok &= IOS_Take(Own2, 0x80, 0xFF, 6);
   }
   if (Mask & mioREU)   // the REU's repeats, where nothing else answers
      for (uint16_t a = 0x0B; a < 256; a++) if (Own2[a] == IOS_Free) Own2[a] = 2;
   return Ok;
}

// What answers one page of a mapped set (Own from IOS_Map, Page IOSD_IO1 or IOSD_IO2): IOS_Free when nothing does, the service when
// one alone does and its own handler may take the whole page (IOSServices Direct), IOS_Table when the access must go through Own.
#define IOS_Table 0xFE
static inline uint8_t IOS_Direct(const uint8_t *Own, uint8_t Page)
{
   uint8_t Sole = IOS_Free;
   for (uint16_t a = 0; a < 256; a++)
   {
      if (Own[a] == IOS_Free || Own[a] == Sole) continue;
      if (Sole != IOS_Free) return IOS_Table;   // two services
      Sole = Own[a];
   }
   return (Sole == IOS_Free || (IOSServices[Sole].Direct & Page)) ? Sole : IOS_Table;
}

// True when the services in Mask can run together: all on this board, no register answered twice, nothing above held twice.
static inline bool IOS_Fits(IOSMask Mask, uint8_t Cfg)
{
   if (Mask & ~IOS_BoardBits) return false;
   uint8_t Held = 0;
   for (uint8_t s = 0; s < IOS_NumServices; s++)
   {
      if (!(Mask & (1u << s))) continue;
      const uint8_t Res = IOSServices[s].Resources;
      if (Held & Res) return false;   // a borrower and an owner differ, so the REU shares the snoop with either KERNAL
      Held |= Res;
   }
   uint8_t Own1[256], Own2[256];
   return IOS_Map(Mask, Cfg, Own1, Own2);
}

// ---- Tested sets -------------------------------------------------------------------------------------------------------------
// IOS_Fits says a set can run (possible). Only sets someone has run on real hardware are offered unless the user allows untested
// ones (key p, miocAllowUntested): none or one service, and the sets listed here for each board. Debug only logs beside a set, so
// it doesn't count. The TR+ list starts with the sets TDrive 0.9.0.80/81 shipped as Special IOs of their own; the TR has single
// services only. Add a set once it has been run on that board.
enum enumIOSSetStatus
{
   IOSS_Possible = 0x01,   // fits (IOS_Fits)
   IOSS_Tested   = 0x02,   // run on this board's hardware
};

static const IOSMask IOSTestedSets[] PROGMEM =
{
#ifdef Fab04_TDrive
   mioTDriveKernal | mioSwiftLink,
   mioTDriveKernal | mioSwiftLink | mioREU,
   mioTDriveKernal | mioREU,
#endif
   0   // end
};

static inline uint8_t IOS_SetStatus(IOSMask Mask, uint8_t Cfg)
{
   if (!IOS_Fits(Mask, Cfg)) return 0;
   const IOSMask m = Mask & ~mioDebug;
   if ((m & (m - 1)) == 0) return IOSS_Possible | IOSS_Tested;   // none or one service
   for (uint8_t i = 0; IOSTestedSets[i]; i++) if (IOSTestedSets[i] == m) return IOSS_Possible | IOSS_Tested;
   return IOSS_Possible;
}

// True when a set may be offered and run: tested, or possible while Cfg allows untested sets
static inline bool IOS_Allowed(IOSMask Mask, uint8_t Cfg)
{
   const uint8_t St = IOS_SetStatus(Mask, Cfg);
   return (St & IOSS_Tested) || ((St & IOSS_Possible) && (Cfg & miocAllowUntested));
}

// ---- The settings page's rows ------------------------------------------------------------------------------------------------
// Keys h-p, one row each (RegMultiIORows); p is a row of a cfg bit only (untested sets: Hide or Allow). A row steps through its settings: Off, then each way of running its service. A
// setting is the row's bits in the set and its bits in the cfg byte (the MIDI type). A key steps to the next setting
// that fits with the rest of the set (Off always does); the page shows "--" for a row that is Off with no other setting that fits.
struct stcIOSSetting
{
   IOSMask     Bits;
   uint8_t     Cfg;
   const char *Label;
};

struct stcIOSRow
{
   IOSMask  Bits;      // all its settings' bits
   uint8_t  CfgMask;   // all its settings' cfg bits
   uint8_t  First;     // its settings in IOSSettings, the first being Off
   uint8_t  Num;
   uint8_t  Width;     // of its field on the page: its longest label
};

static const stcIOSSetting IOSSettings[] =
{
   { 0, 0, "Off" }, { mioMIDI, miocMIDIDatel, "Datel/Siel" }, { mioMIDI, miocMIDISequential, "Sequential" },
      { mioMIDI, miocMIDIPassport, "Passport/Sent" }, { mioMIDI, miocMIDINamesoftIRQ, "Namesoft IRQ" },   //  0 h MIDI
   { 0, 0, "Off" }, { mioSwiftLink, 0, "On" }, { mioSwiftLink, miocSwiftWeb, "Web" },                     //  5 i SwiftLink: On is
   //    a terminal without the browser (a 64 KB queue), Web adds ATBROWSE and its 320 KB queue
   { 0, 0, "Off" }, { mioREU, 0, "On" },                                                                  //  8 j REU (no size: it
   //    takes what RAM the rest of the set leaves, up to 512 KB, and upstream PR 135's /reu.cfg can set it too)
   { 0, 0, "Off" }, { mioGeoRAM, 0, "On" },                                                               // 10 k GeoRAM
   { 0, 0, "Off" }, { mioKernalReplace, 0, "On" },                                                        // 12 l Kernal Replace
   { 0, 0, "Off" }, { mioTDriveKernal, 0, "KERNAL" }, { mioTDriveAgent, 0, "Agent" },                     // 14 m TDrive
   { 0, 0, "Off" }, { mioDebug, 0, "On" },                                                                // 17 n Debug
   { 0, 0, "Off" }, { mioUSBMouse, 0, "On" },                                                             // 19 o USB Mouse
   { 0, 0, "Hide" }, { 0, miocAllowUntested, "Allow" },                                                   // 21 p untested sets
};

static const stcIOSRow IOSRows[mrowNum] =   // in RegMultiIORows order
{
   { mioMIDI,          miocMIDITypeMask,  0, 5, 13 },
   { mioSwiftLink,     miocSwiftWeb,      5, 3,  3 },
   { mioREU,           0,                 8, 2,  3 },
   { mioGeoRAM,        0,                10, 2,  3 },
   { mioKernalReplace, 0,                12, 2,  3 },
   { IOS_TDriveBits,   0,                14, 3,  6 },
   { mioDebug,         0,                17, 2,  3 },
   { mioUSBMouse,      0,                19, 2,  3 },
   { 0,                miocAllowUntested, 21, 2,  5 },
};

// The setting a row is at, as an index into IOSSettings
static inline uint8_t IOS_RowSetting(IOSMask Mask, uint8_t Cfg, uint8_t Row)
{
   const stcIOSRow &R = IOSRows[Row];
   for (uint8_t n = 1; n < R.Num; n++)
   {
      const stcIOSSetting &S = IOSSettings[R.First + n];
      if ((Mask & R.Bits) == S.Bits && (Cfg & R.CfgMask) == S.Cfg) return R.First + n;
   }
   return R.First;   // Off
}

// The set and cfg with Row at setting n of its list (0: Off, which leaves a service's cfg as it was)
static inline void IOS_SetRow(IOSMask *Mask, uint8_t *Cfg, uint8_t Row, uint8_t n)
{
   const stcIOSRow &R = IOSRows[Row];
   const stcIOSSetting &S = IOSSettings[R.First + n];
   *Mask = (*Mask & ~R.Bits) | S.Bits;
   if (n || R.Bits == 0) *Cfg = (*Cfg & ~R.CfgMask) | S.Cfg;   // a row of cfg bits only (p) clears them at its first setting
}

// wRegMultiIOToggle: Row steps to its next setting that leaves a set that fits and is allowed (IOS_Allowed). Turning a service Off
// can leave an untested set (TDrive KERNAL off SwiftLink + REU): then it is skipped too, so a set comes apart in tested steps.
// Hiding untested sets while the set is one clears it.
static inline void IOS_StepRow(IOSMask *Mask, uint8_t *Cfg, uint8_t Row)
{
   if (Row >= mrowNum) return;
   const stcIOSRow &R = IOSRows[Row];
   const uint8_t Cur = IOS_RowSetting(*Mask, *Cfg, Row) - R.First;
   for (uint8_t k = 1; k <= R.Num; k++)
   {
      const uint8_t n = (Cur + k) % R.Num;
      IOSMask m = *Mask;
      uint8_t c = *Cfg;
      IOS_SetRow(&m, &c, Row, n);
      if (IOS_Allowed(m, c)) { *Mask = m; *Cfg = c; return; }
      if (Row == mrowUntested && n == 0) { *Mask = 0; *Cfg = c; return; }
   }
}

// True when Row could be switched on in this set: one of its settings past Off leaves an allowed set.
static inline bool IOS_RowCanRun(IOSMask Mask, uint8_t Cfg, uint8_t Row)
{
   for (uint8_t n = 1; n < IOSRows[Row].Num; n++)
   {
      IOSMask m = Mask;
      uint8_t c = Cfg;
      IOS_SetRow(&m, &c, Row, n);
      if (IOS_Allowed(m, c)) return true;
   }
   return false;
}

// ---- Saved settings ----------------------------------------------------------------------------------------------------------
// The set and cfg as they can run. A set saved by another board or build may not fit here, or be untested here while untested
// sets are hidden: that runs nothing, rather than a set that collides. MultiIOEEPVer is the layout of the Multi IO bytes: on any other value in eepAdMultiIOVer, MultiIOResetEEPROM
// (IOH_MultiIO.c) puts Special IO Off and clears the set once, rather than reading older values into a newer meaning.
#define MultiIOEEPVer 4
static inline uint8_t IOS_SavedCfg(uint8_t Raw) { return Raw & IOS_SavedCfgBits; }
static inline IOSMask IOS_SavedMask(uint8_t Lo, uint8_t Hi, uint8_t Cfg)
{
   const IOSMask Raw = (IOSMask)(Lo | ((IOSMask)Hi << 8));
   const IOSMask Mask = Raw & IOS_BoardBits;
   return (Raw & ~((1u << IOS_NumServices) - 1)) || !IOS_Allowed(Mask, Cfg) ? 0 : Mask;
}

// ---- Menu programs as sets ----------------------------------------------------------------------------------------------
// A menu program names a set (StructMenuItem.IOHndlrAssoc from IOH_MIOSet: enumMenuMIOSets), one row of IOSMenuSets each: its own
// services and cfg, and what it also takes from the default set while Special IO is On (Keep). A set that "plays well with
// others" keeps the default's TDrive, Kernal Replace and Debug (the drive and KERNAL the user works with, and the log), and a
// terminal the default's REU too; a set with Keep 0 runs exactly as listed (the REU tests). A program paired with the REU alone
// doesn't take the default's SwiftLink: its NMI and queues would only cost it RAM. When the merge doesn't fit, the program's own set
// runs alone (IOS_LaunchSet).
#define IOS_LaunchKeep (IOS_TDriveBits | mioKernalReplace | mioDebug)

enum enumIOSMenuSetFlags
{
   IOSF_BoardTDrive = 0x01,   // its own set has the TDrive this board runs: KERNAL on the TR+, the agent on the TR
   IOSF_UseDefault  = 0x02,   // runs with the default set as it is when that holds TDrive (TDrive Config)
};

struct stcIOSMenuSet
{
   IOSMask Mask;      // its own services, as well as the board's TDrive with IOSF_BoardTDrive
   IOSMask Keep;      // what it takes from the default set too, if that fits; 0: exactly its own set
   uint8_t CfgMask;   // the cfg bits it sets
   uint8_t Cfg;
   uint8_t Flags;     // enumIOSMenuSetFlags
};

static const stcIOSMenuSet IOSMenuSets[] PROGMEM =   // in enumMenuMIOSets order
{
   { mioSwiftLink, IOS_LaunchKeep | mioREU, miocSwiftWeb,     miocSwiftWeb,       0 },                  // MIO_SwiftLink: with the
   //    browser, as the SwiftLink Special IO
   { mioUSBMouse,  IOS_LaunchKeep,          0,                0,                  0 },                  // MIO_USBMouse
   { mioREU,       0,                       0,                0,                  0 },                  // MIO_REU: the REU tests
   { mioMIDI,      IOS_LaunchKeep,          miocMIDITypeMask, miocMIDIDatel,      0 },                  // MIO_MIDIDatel
   { mioMIDI,      IOS_LaunchKeep,          miocMIDITypeMask, miocMIDISequential, 0 },                  // MIO_MIDISequential
   { mioMIDI,      IOS_LaunchKeep,          miocMIDITypeMask, miocMIDIPassport,   0 },                  // MIO_MIDIPassport
   { 0,            IOS_LaunchKeep,          0,                0,                  IOSF_BoardTDrive | IOSF_UseDefault },
   //    MIO_TDrive: TDrive Config
   { mioSwiftLink, IOS_LaunchKeep | mioREU, miocSwiftWeb,     miocSwiftWeb,       IOSF_BoardTDrive },   // MIO_SwiftLinkTDrive:
   //    CCGMS, which downloads to the drive
};
static_assert(sizeof(IOSMenuSets) / sizeof(IOSMenuSets[0]) == MIO_NumSets - IOH_MIOSet, "a row of IOSMenuSets for each MIO_ set");

static inline IOSMask IOS_BoardTDrive() { return (IOS_BoardBits & mioTDriveKernal) ? mioTDriveKernal : (IOS_BoardBits & mioTDriveAgent); }

// A menu program's own set, with its cfg bits set in *Cfg. 0 for anything else, or for a set this board can't run (the REU on the TR).
static inline IOSMask IOS_MenuSet(uint8_t Assoc, uint8_t *Cfg)
{
   if (Assoc < IOH_MIOSet || Assoc >= MIO_NumSets) return 0;
   const stcIOSMenuSet &S = IOSMenuSets[Assoc - IOH_MIOSet];
   const IOSMask Mask = S.Mask | ((S.Flags & IOSF_BoardTDrive) ? IOS_BoardTDrive() : 0);
   if (Mask == 0 || (Mask & ~IOS_BoardBits)) return 0;
   *Cfg = (*Cfg & ~S.CfgMask) | S.Cfg;
   return Mask;
}

// The set a menu program runs: Default is the saved set while Special IO is On (0 while it is Off), SavedCfg the saved cfg. False
// when Assoc is no set this board runs. A program's own TDrive replaces the default's. The merge runs only when it is allowed
// (IOS_Allowed); otherwise the program's own set, or that without its TDrive.
static inline bool IOS_LaunchSet(uint8_t Assoc, IOSMask Default, uint8_t SavedCfg, IOSMask *Mask, uint8_t *Cfg)
{
   uint8_t c = SavedCfg;
   const IOSMask Own = IOS_MenuSet(Assoc, &c);
   if (Own == 0) return false;
   const stcIOSMenuSet &S = IOSMenuSets[Assoc - IOH_MIOSet];
   if ((S.Flags & IOSF_UseDefault) && (Default & IOS_TDriveBits)) { *Mask = Default; *Cfg = SavedCfg; return true; }
   const IOSMask Keep = S.Keep & ~((Own & IOS_TDriveBits) ? IOS_TDriveBits : 0);
   const IOSMask Merged = Own | (Default & Keep);
   if (IOS_Allowed(Merged, c))   *Mask = Merged;
   else if (IOS_Allowed(Own, c)) *Mask = Own;
   else                          *Mask = Own & ~IOS_TDriveBits;   // CCGMS on the TR: SwiftLink beside the agent isn't tested
   *Cfg = c;
   return true;
}

// ---- The Special IO list ---------------------------------------------------------------------------------------------------
// None (Special IO Off) and Multi IO (On). The single-service and TDrive handlers stay, for GEOS, the C128's agent, the menu's
// own programs that aren't Multi IO sets, but every service is chosen in Multi IO now.
static inline bool IOS_InList(uint8_t ioh) { return ioh == IOH_None || ioh == IOH_MultiIO; }

// rwRegNextIOHndlr written with Written while it held Old, LastSelectable being the end of the list. The settings page steps
// with Old+1 / Old-1 (keys a/A); a step goes to the next entry in the list, so with two entries either key turns Special IO on or
// off. Any other value is taken as it is, with the wrap the list always had (the 'b' key's IOH_None).
static inline uint8_t IOS_Step(uint8_t Old, uint8_t Written, uint8_t LastSelectable)
{
   int8_t Dir;
   if      (Written == (uint8_t)(Old + 1)) Dir = 1;
   else if (Written == (uint8_t)(Old - 1)) Dir = -1;
   else if (Written & 0x80) return LastSelectable;
   else return (Written > LastSelectable) ? 0 : Written;

   uint8_t Pos = Old;
   if (Old > LastSelectable) Pos = (Dir > 0) ? LastSelectable : 0;   // from outside the list: to its first or last entry
   for (uint16_t n = 0; n <= LastSelectable; n++)
   {
      if (Dir > 0) Pos = (Pos >= LastSelectable) ? 0 : Pos + 1;
      else         Pos = (Pos == 0) ? LastSelectable : Pos - 1;
      if (IOS_InList(Pos)) break;
   }
   return Pos;
}

// ---- The page's fields -------------------------------------------------------------------------------------------------------
// rsstMultiIO: ten fields, each ending in a 0, that the settings page prints one at a time at its own place next to its key
// (PrintSerialStringLoaded stops at each 0 and carries on from there): Special IO On / Off (a), then each row's setting in key
// order (h-p), "--" for a row that is Off and can't be switched on. Fields are padded to the row's width so they overwrite the
// last ones on the C64 screen. The key letters and labels live in the settings page, since the TR's PETSCII conversion drops
// reverse-video codes. a/A changes the first field without changing the set, so it is rewritten with each read (IOS_PutOnOff).
// Buf takes IOS_DescribeSize bytes.
#define IOS_OnOffWidth   3
#define IOS_DescribeSize ((IOS_OnOffWidth + 1) + (13 + 1) + (3 + 1) + (3 + 1) + (3 + 1) + (3 + 1) + (6 + 1) + (3 + 1) + (3 + 1) + (5 + 1))
static inline char *IOS_PutField(char *p, const char *Text, uint8_t Width)
{
   uint8_t n = 0;
   for (; *Text && n < Width; n++) *p++ = *Text++;
   for (; n < Width; n++) *p++ = ' ';
   *p++ = 0;
   return p;
}
static inline void IOS_PutOnOff(char *Buf, bool On) { IOS_PutField(Buf, On ? "On" : "Off", IOS_OnOffWidth); }
static inline char *IOS_Describe(char *Buf, bool On, IOSMask Mask, uint8_t Cfg)
{
   char *p = IOS_PutField(Buf, On ? "On" : "Off", IOS_OnOffWidth);
   for (uint8_t Row = 0; Row < mrowNum; Row++)
   {
      const uint8_t s = IOS_RowSetting(Mask, Cfg, Row);
      const bool Dash = s == IOSRows[Row].First && !IOS_RowCanRun(Mask, Cfg, Row);
      p = IOS_PutField(p, Dash ? "--" : IOSSettings[s].Label, IOSRows[Row].Width);
   }
   return Buf;
}

#endif // IOSERVICES_H
