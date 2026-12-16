// SPDX-License-Identifier: MIT
// The "Multi IO" Special IO: the services the TeensyROM emulates beside the menu (MIDI, SwiftLink, the REU, GeoRAM, Kernal
// Replace, TDrive, Debug, the USB mouse), run together as one set. With None it is all the Special IO list holds, so the settings
// page shows it as Special IO On / Off (key a), and keys h-o set each service. The set is two bytes in EEPROM (eepAdMultiIOMask
// and eepAdMultiIOMask2, RegMultiIOBits in Menu_Regs.h), its settings a third (eepAdMultiIOCfg: the MIDI type and the REU size).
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
#define IOS_SavedCfgBits (miocMIDITypeMask | miocREU128)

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

struct stcIOSService
{
   const char *Label;      // for the serial log
   uint8_t     Resources;  // enumIOSResource
};

static const stcIOSService IOSServices[IOS_NumServices] =   // in RegMultiIOBits order
{
   { "MIDI",           IOSR_IRQ },
   { "SwiftLink",      IOSR_CycleHook | IOSR_NMI },
   { "REU",            IOSR_SnoopBorrow | IOSR_IRQ | IOSR_RAMBanks },
   { "GeoRAM",         IOSR_RAMBanks },
   { "USB Mouse",      0 },
   { "TDrive KERNAL",  IOSR_SnoopOwner | IOSR_Drive },
   { "TDrive Agent",   IOSR_Drive },
   { "Kernal Replace", IOSR_SnoopOwner },
   { "Debug",          0 },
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

// ---- The settings page's rows ------------------------------------------------------------------------------------------------
// Keys h-o, one row each (RegMultiIORows). A row steps through its settings: Off, then each way of running its service. A
// setting is the row's bits in the set and its bits in the cfg byte (the MIDI type, the REU size). A key steps to the next setting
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
   { 0, 0, "Off" }, { mioSwiftLink, 0, "On" },                                                            //  5 i SwiftLink
   { 0, 0, "Off" }, { mioREU, miocREU128, "128KB" }, { mioREU, 0, "512KB" },                              //  7 j REU
   { 0, 0, "Off" }, { mioGeoRAM, 0, "On" },                                                               // 10 k GeoRAM
   { 0, 0, "Off" }, { mioKernalReplace, 0, "On" },                                                        // 12 l Kernal Replace
   { 0, 0, "Off" }, { mioTDriveKernal, 0, "KERNAL" }, { mioTDriveAgent, 0, "Agent" },                     // 14 m TDrive
   { 0, 0, "Off" }, { mioDebug, 0, "On" },                                                                // 17 n Debug
   { 0, 0, "Off" }, { mioUSBMouse, 0, "On" },                                                             // 19 o USB Mouse
};

static const stcIOSRow IOSRows[mrowNum] =   // in RegMultiIORows order
{
   { mioMIDI,          miocMIDITypeMask,  0, 5, 13 },
   { mioSwiftLink,     0,                 5, 2,  3 },
   { mioREU,           miocREU128,        7, 3,  5 },
   { mioGeoRAM,        0,                10, 2,  3 },
   { mioKernalReplace, 0,                12, 2,  3 },
   { IOS_TDriveBits,   0,                14, 3,  6 },
   { mioDebug,         0,                17, 2,  3 },
   { mioUSBMouse,      0,                19, 2,  3 },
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

// The set and cfg with Row at setting n of its list (0: Off, which leaves the cfg as it was)
static inline void IOS_SetRow(IOSMask *Mask, uint8_t *Cfg, uint8_t Row, uint8_t n)
{
   const stcIOSRow &R = IOSRows[Row];
   const stcIOSSetting &S = IOSSettings[R.First + n];
   *Mask = (*Mask & ~R.Bits) | S.Bits;
   if (n) *Cfg = (*Cfg & ~R.CfgMask) | S.Cfg;
}

// wRegMultiIOToggle: Row steps to its next setting that fits with the rest of the set; Off always does.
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
      if (n == 0 || IOS_Fits(m, c)) { *Mask = m; *Cfg = c; return; }
   }
}

// True when Row could be switched on in this set: one of its settings past Off fits.
static inline bool IOS_RowCanRun(IOSMask Mask, uint8_t Cfg, uint8_t Row)
{
   for (uint8_t n = 1; n < IOSRows[Row].Num; n++)
   {
      IOSMask m = Mask;
      uint8_t c = Cfg;
      IOS_SetRow(&m, &c, Row, n);
      if (IOS_Fits(m, c)) return true;
   }
   return false;
}

// ---- Saved settings ----------------------------------------------------------------------------------------------------------
// The set and cfg as they can run. A set saved by another board or build may not fit here: that runs nothing, rather than a set
// that collides. (MultiIOMigrateEEPROM gives bytes an older build never wrote their values before anything reads them.)
static inline uint8_t IOS_SavedCfg(uint8_t Raw) { return Raw & IOS_SavedCfgBits; }
static inline IOSMask IOS_SavedMask(uint8_t Lo, uint8_t Hi, uint8_t Cfg)
{
   const IOSMask Raw = (IOSMask)(Lo | ((IOSMask)Hi << 8));
   const IOSMask Mask = Raw & IOS_BoardBits;
   return (Raw & ~((1u << IOS_NumServices) - 1)) || !IOS_Fits(Mask, Cfg) ? 0 : Mask;
}

// ---- Handlers and menu programs as sets --------------------------------------------------------------------------------------
// The services a single-service or TDrive handler runs, with its MIDI type or REU size put in *Cfg (512 KB, as the REU Special
// IO allocates). 0 when it is none of them (a cartridge, ASID, Multi IO...). For the settings an older build saved.
static inline IOSMask IOS_MaskOf(uint8_t ioh, uint8_t *Cfg)
{
   uint8_t Type;
   switch (ioh)
   {
      case IOH_Swiftlink:        return mioSwiftLink;
      case IOH_MIDI_Datel:       Type = miocMIDIDatel;       break;
      case IOH_MIDI_Sequential:  Type = miocMIDISequential;  break;
      case IOH_MIDI_Passport:    Type = miocMIDIPassport;    break;
      case IOH_MIDI_NamesoftIRQ: Type = miocMIDINamesoftIRQ; break;
#ifdef Fab04_REU
      case IOH_REU:              *Cfg &= ~miocREU128; return mioREU;
      case IOH_REU_TRPage:       *Cfg &= ~miocREU128; return mioREU | mioUSBMouse;
#endif
#ifdef Fab04_KernalReplace
      case IOH_KernalReplace:    return mioKernalReplace;
#endif
      case IOH_Debug:            return mioDebug;
      case IOH_GeoRAM:           return mioGeoRAM | mioUSBMouse;
      case IOH_USBMouse:         return mioUSBMouse;
#ifdef Fab04_TDrive
      case IOH_TDrive:           return mioTDriveKernal;
#endif
#ifdef TDrive_Agent
      case IOH_TDriveAgent:      return mioTDriveAgent;
#endif
      default:                   return 0;
   }
   *Cfg = (*Cfg & ~miocMIDITypeMask) | Type;
   return mioMIDI;
}

// A menu program's own set (StructMenuItem.IOHndlrAssoc from IOH_MIOSet: enumMenuMIOSets), with its MIDI type or REU size in
// *Cfg. 0 for anything else. TDrive Config gets the TDrive this board runs.
static inline IOSMask IOS_MenuSet(uint8_t Assoc, uint8_t *Cfg)
{
   switch (Assoc)
   {
      case MIO_SwiftLink:      return mioSwiftLink;
      case MIO_USBMouse:       return mioUSBMouse;
      case MIO_REU:            *Cfg &= ~miocREU128; return mioREU & IOS_BoardBits;
      case MIO_MIDIDatel:      *Cfg = (*Cfg & ~miocMIDITypeMask) | miocMIDIDatel;      return mioMIDI;
      case MIO_MIDISequential: *Cfg = (*Cfg & ~miocMIDITypeMask) | miocMIDISequential; return mioMIDI;
      case MIO_MIDIPassport:   *Cfg = (*Cfg & ~miocMIDITypeMask) | miocMIDIPassport;   return mioMIDI;
      case MIO_TDrive:         return (IOS_BoardBits & mioTDriveKernal) ? mioTDriveKernal : (IOS_BoardBits & mioTDriveAgent);
      default:                 return 0;
   }
}

// The set a menu program runs with while Special IO is On: its own services, the default set's TDrive, Kernal Replace and Debug
// (the drive and KERNAL the user works with, and the log), and for a SwiftLink program the default's REU too (a terminal may want
// both). A program paired with the REU alone doesn't get the default's SwiftLink: its NMI and receive queues would only cost it
// RAM. TDriveSwift_Remap runs the program's own set alone when this doesn't fit.
#define IOS_LaunchKeep (IOS_TDriveBits | mioKernalReplace | mioDebug)
static inline IOSMask IOS_LaunchMask(IOSMask DefaultMask, IOSMask ProgMask)
{
   return ProgMask | (DefaultMask & IOS_LaunchKeep) | ((ProgMask & mioSwiftLink) ? (DefaultMask & mioREU) : 0);
}

// ---- Older settings --------------------------------------------------------------------------------------------------------
// Once, on the first start after an update (MultiIOMigrateEEPROM, IOH_MultiIO.c): the Special IO an older build saved, as None or
// Multi IO and a set. Ver says which numbering the saved byte uses above USB Mouse; below it every build agrees.
//  - Ver 0, TDrive 0.9.0.80/81: TDrive, TDrive+SwiftLink, TDrive+SwiftLink+REU, TDrive+REU, TDrive Agent on the TR+; the agent alone
//    on the TR. The combinations become Multi IO with the same services.
//  - Ver 1 and 2, the Multi IO builds before USB Keyboard's slot: TDrive (TR+), TDrive Agent, Multi IO. Each now sits one later.
// This build holds IOH_UsbKbd right after USB Mouse, where upstream PR 124 puts USB Keyboard, so the numbers after it never move again.
// (A board coming from an upstream build with USB Keyboard saved reads that number as TDrive, as Ver 0 has it.) Then each single
// service becomes the set, since the a/A list now holds None and Multi IO only; anything else becomes None. *Mask and *Cfg come in
// as saved.
#define MultiIOEEPVer 3
static inline uint8_t IOS_MigrateIOH(uint8_t Saved, uint8_t Ver, IOSMask *Mask, uint8_t *Cfg)
{
   if (Saved > IOH_USBMouse)
   {
      const int Old = (int)Saved - IOH_USBMouse;   // 1 on: the first entry after USB Mouse in the older build
      if (Ver >= 1)
      {
#ifdef Fab04_TDrive
         static const uint8_t Was[] = { IOH_TDrive, IOH_TDriveAgent, IOH_MultiIO };
#else
         static const uint8_t Was[] = { IOH_TDriveAgent, IOH_MultiIO };
#endif
         Saved = (Old <= (int)sizeof(Was)) ? Was[Old - 1] : (uint8_t)IOH_None;
      }
      else
      {
#if defined(Fab04_TDrive) && defined(Fab04_REU)
         static const IOSMask OldSets[3] = { mioTDriveKernal | mioSwiftLink, mioTDriveKernal | mioSwiftLink | mioREU, mioTDriveKernal | mioREU };
         if (Old >= 2 && Old <= 4)
         {
            *Mask = OldSets[Old - 2];
            *Cfg &= ~miocREU128;
            return IOH_MultiIO;
         }
         Saved = (uint8_t)((Old == 1) ? IOH_TDrive : (Old == 5) ? IOH_TDriveAgent : IOH_None);
#else
         Saved = (uint8_t)((Old == 1) ? IOH_TDriveAgent : IOH_None);
#endif
      }
   }
   if (Saved == IOH_None || Saved == IOH_MultiIO) return Saved;
   uint8_t c = *Cfg;
   const IOSMask m = IOS_MaskOf(Saved, &c);
   if (m && IOS_Fits(m, c)) { *Mask = m; *Cfg = c; return IOH_MultiIO; }
   return IOH_None;
}

// ---- The Special IO list ---------------------------------------------------------------------------------------------------
// None (Special IO Off) and Multi IO (On). The single-service and TDrive handlers stay, for GEOS, the C128's agent, the menu's
// own programs that aren't Multi IO sets and older settings, but every service is chosen in Multi IO now.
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
// rsstMultiIO: nine fields, each ending in a 0, that the settings page prints one at a time at its own place next to its key
// (PrintSerialStringLoaded stops at each 0 and carries on from there): Special IO On / Off (a), then each row's setting in key
// order (h-o), "--" for a row that is Off and can't be switched on. Fields are padded to the row's width so they overwrite the
// last ones on the C64 screen. The key letters and labels live in the settings page, since the TR's PETSCII conversion drops
// reverse-video codes. a/A changes the first field without changing the set, so it is rewritten with each read (IOS_PutOnOff).
// Buf takes IOS_DescribeSize bytes.
#define IOS_OnOffWidth   3
#define IOS_DescribeSize ((IOS_OnOffWidth + 1) + (13 + 1) + (3 + 1) + (5 + 1) + (3 + 1) + (3 + 1) + (6 + 1) + (3 + 1) + (3 + 1))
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
