// SPDX-License-Identifier: MIT
// The "Multi IO" Special IO: one entry in the Special IO list (IOH_MultiIO) that runs a set of services together. The set is a
// byte in EEPROM (eepAdMultiIOMask, RegMultiIOBits in Menu_Regs.h), its settings another (eepAdMultiIOCfg: the MIDI type).
//
// This file is the IO map that decides which sets can run: which IO1 / IO2 registers each service answers, and what else only
// one service can hold (the bus snoop, the cycle hook, the interrupt lines, the RAM banks). IOS_Map() also builds the table the
// handler dispatches from (IOH_MultiIO.c), so the settings page and the handler can't disagree about what fits.
//
// No Teensy dependencies: tests/io_services_harness.cpp builds it on the host after the same Menu_Regs.h.
// Needs Menu_Regs.h (enumIOHandlers, RegMultiIOBits, RegMultiIOCfgMasks) and the board flags (Common_Defs.h) first. Full build only.

#ifndef IOSERVICES_H
#define IOSERVICES_H

#include <stdint.h>

#define IOS_NumServices 7      // RegMultiIOBits bits 0-6; bit 7 is reserved
#define IOS_Free        0xFF   // IOS_Map(): no service answers this register

// The services this board can run: the REU and TDrive KERNAL need the TR+ (GeoRAM has no DMA, so it runs on every TR).
static const uint8_t IOS_BoardBits = mioMIDI | mioSwiftLink | mioGeoRAM | mioUSBMouse
#ifdef Fab04_REU
   | mioREU
#endif
#ifdef Fab04_TDrive
   | mioTDriveKernal
#endif
#ifdef TDrive_Agent
   | mioTDriveAgent
#endif
   ;

#define IOS_TDriveBits (mioTDriveKernal | mioTDriveAgent)

// The running set: what "Multi IO" runs, or will run when the menu starts a program (TDriveSwift_Remap, IOH_MultiIO.c). In the
// menu it is the saved set (InitHndlr_TeensyROM, MultiIOChange).
volatile uint8_t MultiIOMask = 0;
volatile uint8_t MultiIOCfg  = 0;

// ---- What only one service can hold ----------------------------------------------------------------------------------------
// The bus snoop (fBusSnoop) is one pointer: TDrive KERNAL owns it on every cycle (KernalCheck); the REU only borrows it while a
// command waits for a store to $FF00, and IOH_TDriveREU.c chains the two (TDREU_Snoop), so an owner and a borrower can share it
// but two of either can't. The cycle callback is one slot. The IRQ line is shared on a real C64, but MIDI and the REU each clear
// it without asking the other, so they are kept apart. The REU and GeoRAM each take the RAM banks (AllocRAMBanks) and the
// special button (save to SD). The two TDrives run the same drive.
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
   const char *Label;      // as rsstMultiIO shows it
   uint8_t     Resources;  // enumIOSResource
};

static const stcIOSService IOSServices[IOS_NumServices] =   // in RegMultiIOBits order
{
   { "MIDI",          IOSR_IRQ },
   { "SwiftLink",     IOSR_CycleHook | IOSR_NMI },
   { "REU",           IOSR_SnoopBorrow | IOSR_IRQ | IOSR_RAMBanks },
   { "GeoRAM",        IOSR_RAMBanks },
   { "USB Mouse",     0 },
   { "TDrive KERNAL", IOSR_SnoopOwner | IOSR_Drive },
   { "TDrive Agent",  IOSR_Drive },
};

static const char *const IOSMIDITypes[4] = { "Datel/Siel", "Sequential", "Passport", "Namesoft IRQ" };   // miocMIDIDatel..

// ---- The IO map ------------------------------------------------------------------------------------------------------------
// Offsets into IO1 ($DE00) and IO2 ($DF00):
//   MIDI       IO1 $04-$07 Datel, $00-$03 Sequential and Namesoft, $08-$09 Passport (IOH_MIDI.c)
//   SwiftLink  IO1 $00-$03 ACIA, $07 Turbo232 enhanced speed (IOH_Swiftlink.c)
//   REU        IO2 $00-$0A registers; $0B-$FF only repeat them (a 1764/1750 decodes 5 address lines), so others may take them
//   GeoRAM     IO1 $00-$FF the 256-byte window, IO2 $80-$FF the page registers (IOH_GeoRAM.c)
//   USB Mouse  the TR page (TRPageIO): mouse $00-$05, block device $08-$0E, its ID $10-$12, its window $40-$7F. In IO2, as with
//              GeoRAM; in IO1 when the REU or the agent holds the low half of IO2, as with "REU+USB Mouse/Disk". The GEOS driver
//              looks at $DF10 first, then $DE10 (tools/geos/trmouse128.asm).
//   TDrive K.  IO1 $10-$1A mailbox (TD_MboxBase), IO2 $80-$FF window (VIO_WIN_OFS) (IOH_TDrive.c)
//   Agent      IO1 $08-$FF the agent, IO2 $00-$0A mailbox, $80-$FF window (IOH_TDriveAgent.c)
static inline bool IOS_MouseInIO1(uint8_t Mask) { return (Mask & (mioREU | mioTDriveAgent)) != 0; }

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
static inline bool IOS_Map(uint8_t Mask, uint8_t Cfg, uint8_t *Own1, uint8_t *Own2)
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
      uint8_t *Own = IOS_MouseInIO1(Mask) ? Own1 : Own2;
      Ok &= IOS_Take(Own, 0x00, 0x05, 4);
      Ok &= IOS_Take(Own, 0x08, 0x0E, 4);
      Ok &= IOS_Take(Own, 0x10, 0x12, 4);
      Ok &= IOS_Take(Own, 0x40, 0x7F, 4);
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
static inline bool IOS_Fits(uint8_t Mask, uint8_t Cfg)
{
   if (Mask & ~IOS_BoardBits) return false;
   uint8_t Held = 0;
   for (uint8_t s = 0; s < IOS_NumServices; s++)
   {
      if (!(Mask & (1u << s))) continue;
      const uint8_t Res = IOSServices[s].Resources;
      if (Held & Res) return false;   // a borrower and an owner differ, so the REU and TDrive KERNAL share the snoop
      Held |= Res;
   }
   uint8_t Own1[256], Own2[256];
   return IOS_Map(Mask, Cfg, Own1, Own2);
}

// wRegMultiIOToggle: the set with Bit switched. Switching a service off always works; switching one on works when the set
// then fits, after switching off the other TDrive (only one runs). Otherwise the set stays as it was.
static inline uint8_t IOS_Toggle(uint8_t Mask, uint8_t Cfg, uint8_t Bit)
{
   Bit &= IOS_BoardBits;
   if (Bit == 0 || (Bit & (Bit - 1))) return Mask;   // one service at a time
   if (Mask & Bit) return Mask & ~Bit;
   uint8_t New = Mask | Bit;
   if (Bit & IOS_TDriveBits) New &= ~(IOS_TDriveBits & ~Bit);
   return IOS_Fits(New, Cfg) ? New : Mask;
}

// wRegMultiIOMIDINext: the next MIDI type that fits the set (the same one when no other does).
static inline uint8_t IOS_NextMIDIType(uint8_t Mask, uint8_t Cfg)
{
   for (uint8_t n = 1; n < 4; n++)
   {
      const uint8_t New = (Cfg & ~miocMIDITypeMask) | ((Cfg + n) & miocMIDITypeMask);
      if (!(Mask & mioMIDI) || IOS_Fits(Mask, New)) return New;
   }
   return Cfg;
}

// ---- The Special IO list ---------------------------------------------------------------------------------------------------
// The single services keep their own entries (SwiftLink, the MIDI types, the REU, GeoRAM, USB Mouse...); the TDrive handlers are
// left out of the a/A list (TDrive is chosen in Multi IO) but still run when older settings hold one, and for a C128.
static inline bool IOS_InList(uint8_t ioh)
{
   switch (ioh)
   {
#ifdef Fab04_TDrive
      case IOH_TDrive: case IOH_TDriveSwift:
   #ifdef Fab04_REU
      case IOH_TDriveSwiftREU: case IOH_TDriveREU:
   #endif
#endif
#ifdef TDrive_Agent
      case IOH_TDriveAgent:
#endif
         return false;
      default: return true;
   }
}

// rwRegNextIOHndlr written with Written while it held Old, LastSelectable being the end of the list. The settings page steps
// with Old+1 / Old-1 (keys a/A); a step goes to the next entry in the list. Any other value is taken as it is, with the wrap the
// list always had (the 'b' key's IOH_None).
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

// ---- Handlers as sets ------------------------------------------------------------------------------------------------------
// The services a single-service or TDrive handler runs (for TDriveSwift_Remap, and for older settings that hold a TDrive
// handler), with the MIDI type put in *Cfg for a MIDI one. 0 when it is none of them (a cartridge, ASID, Multi IO...).
static inline uint8_t IOS_MaskOf(uint8_t ioh, uint8_t *Cfg)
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
      case IOH_REU:              return mioREU;
      case IOH_REU_TRPage:       return mioREU | mioUSBMouse;
#endif
      case IOH_GeoRAM:           return mioGeoRAM | mioUSBMouse;
      case IOH_USBMouse:         return mioUSBMouse;
#ifdef Fab04_TDrive
      case IOH_TDrive:           return mioTDriveKernal;
      case IOH_TDriveSwift:      return mioTDriveKernal | mioSwiftLink;
   #ifdef Fab04_REU
      case IOH_TDriveSwiftREU:   return mioTDriveKernal | mioSwiftLink | mioREU;
      case IOH_TDriveREU:        return mioTDriveKernal | mioREU;
   #endif
#endif
#ifdef TDrive_Agent
      case IOH_TDriveAgent:      return mioTDriveAgent;
#endif
      default:                   return 0;
   }
   *Cfg = (*Cfg & ~miocMIDITypeMask) | Type;
   return mioMIDI;
}

// The set a program the menu pairs with a Special IO runs with when the default set holds TDrive: the program's own services,
// the default's TDrive, and for a SwiftLink program the default's REU too (a terminal may want both). A program paired with the
// REU alone doesn't get the default's SwiftLink: its NMI and receive queues would only cost it RAM.
static inline uint8_t IOS_LaunchMask(uint8_t DefaultMask, uint8_t ProgMask)
{
   return ProgMask | (DefaultMask & IOS_TDriveBits) | ((ProgMask & mioSwiftLink) ? (DefaultMask & mioREU) : 0);
}

// rsstMultiIO: eight fields, each ending in a 0, that the settings page prints one at a time at its own place next to its key
// (PrintSerialStringLoaded stops at each 0 and carries on from there): the state of each service in bit order (h-n),
// "On", "Off", or "--" where switching it on can't fit, then the MIDI type (o). Fields are padded so they overwrite the last
// ones on the C64 screen. The key letters and labels live in the settings page, since the TR's PETSCII conversion drops
// reverse-video codes. Buf takes IOS_DescribeSize bytes.
#define IOS_StateWidth   3
#define IOS_MIDITypeWidth 12
#define IOS_DescribeSize (IOS_NumServices * (IOS_StateWidth + 1) + IOS_MIDITypeWidth + 1)
static inline char *IOS_PutField(char *p, const char *Text, uint8_t Width)
{
   uint8_t n = 0;
   for (; *Text && n < Width; n++) *p++ = *Text++;
   for (; n < Width; n++) *p++ = ' ';
   *p++ = 0;
   return p;
}
static inline char *IOS_Describe(char *Buf, uint8_t Mask, uint8_t Cfg)
{
   char *p = Buf;
   for (uint8_t s = 0; s < IOS_NumServices; s++)
   {
      const uint8_t Bit = 1u << s;
      p = IOS_PutField(p, (Mask & Bit) ? "On" : (IOS_Toggle(Mask, Cfg, Bit) != Mask) ? "Off" : "--", IOS_StateWidth);
   }
   IOS_PutField(p, IOSMIDITypes[Cfg & miocMIDITypeMask], IOS_MIDITypeWidth);
   return Buf;
}

#endif // IOSERVICES_H
