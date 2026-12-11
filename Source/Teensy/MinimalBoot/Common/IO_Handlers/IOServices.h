// SPDX-License-Identifier: MIT
// Special IO services that can share the one Special IO slot: TDrive, SwiftLink and the REU (RegIOServiceBits in Menu_Regs.h).
//
// The firmware runs one IO handler at a time (IOHandler[CurrentIOHandler]), so a set of services is a handler of its own that
// splits the IO pages between its members (IOH_TDriveSwift.c, IOH_TDriveREU.c, IOH_TDriveSwiftREU.c, IOH_Swiftlink_REU.c). This
// file holds the IO map those splits follow and the one table that says which handler holds which set, so the settings page can
// show the services as on/off switches (wRegIOServices, rsstIOServices) and refuse a set that the map says collides or that no
// handler holds yet. The Special IO list (a/A) shows only the single services; a set is reached with the switches.
//
// No Teensy dependencies: tests/io_services_harness.cpp builds it on the host after the same Menu_Regs.h.
// Needs Menu_Regs.h (enumIOHandlers, RegIOServiceBits) and the board flags (Common_Defs.h) first. Full build only.

#ifndef IOSERVICES_H
#define IOSERVICES_H

#include <stdint.h>

#define IOS_AllServices (riosTDrive | riosSwiftLink | riosREU)
#define IOS_NoHandler   0xFF   // IOSHandler[]: no handler holds this set (yet). IOS_MaskOf(): not a service handler

// ---- The IO map ------------------------------------------------------------------------------------------------------------
// One line per register range a service answers, as an offset into its page (IO1 $DE00, IO2 $DF00). A mirror range only
// repeats registers that are answered elsewhere (the REU's 11 registers ghost every 32 bytes over IO2, as on a 1764/1750), so
// another service can take it over; two ranges that are not mirrors may not overlap.
enum enumIOSPage { IOS_IO1 = 1, IOS_IO2 = 2 };

struct stcIOSClaim
{
   uint8_t Service;  // RegIOServiceBits
   uint8_t Page;     // enumIOSPage
   uint8_t Lo, Hi;   // offsets in the page, inclusive
   bool    Mirror;   // only repeats registers answered elsewhere
};

static const stcIOSClaim IOSClaims[] =
{
#ifdef Fab04_TDrive  // the KERNAL TDrive (IOH_TDrive.c)
   { riosTDrive,    IOS_IO1, 0x10, 0x1A, false },  // mailbox registers (TD_MboxBase, tdrive_io.h)
   { riosTDrive,    IOS_IO2, 0x80, 0xFF, false },  // 128-byte window (VIO_WIN_OFS)
#else                // the TR's TDrive is the agent (IOH_TDriveAgent.c)
   { riosTDrive,    IOS_IO1, 0x08, 0xFF, false },  // the 6502 agent's code
   { riosTDrive,    IOS_IO2, 0x00, 0x0A, false },  // mailbox registers
   { riosTDrive,    IOS_IO2, 0x80, 0xFF, false },  // 128-byte window
#endif
   { riosSwiftLink, IOS_IO1, 0x00, 0x03, false },  // ACIA data, status, command, control (IOH_Swiftlink.c)
   { riosSwiftLink, IOS_IO1, 0x07, 0x07, false },  // Turbo232 enhanced speed
   { riosREU,       IOS_IO2, 0x00, 0x0A, false },  // REU registers (IOH_REU.c)
   { riosREU,       IOS_IO2, 0x0B, 0xFF, true  },  // their ghosts
};

// What else a service holds that only one can have. The bus snoop (fBusSnoop) is one pointer: the KERNAL TDrive owns it on
// every cycle (KernalCheck); the REU only borrows it while a command waits for a store to $FF00, and IOH_TDriveREU.c chains
// the two (TDREU_Snoop), so an owner and a borrower can share it but two of either can't. The cycle callback is one slot.
enum enumIOSResource
{
   IOSR_SnoopOwner   = 0x01,  // fBusSnoop on every cycle
   IOSR_SnoopBorrow  = 0x02,  // fBusSnoop while a trigger is armed, handed back after (chained, see above)
   IOSR_CycleHook    = 0x04,  // CycleHndlr
   IOSR_NMI          = 0x08,
   IOSR_IRQ          = 0x10,
};

struct stcIOSService
{
   uint8_t     Bit;        // RegIOServiceBits
   const char *Label;      // as rsstIOServices shows it
   uint8_t     Resources;  // enumIOSResource
};

static const stcIOSService IOSServices[] =
{
#ifdef Fab04_TDrive
   { riosTDrive,    "TDrive", IOSR_SnoopOwner },
#else
   { riosTDrive,    "TDrive", 0 },             // the agent needs no bus snoop
#endif
   { riosSwiftLink, "Swift",  IOSR_CycleHook | IOSR_NMI },
   { riosREU,       "REU",    IOSR_SnoopBorrow | IOSR_IRQ },
};
#define IOS_NumServices ((uint8_t)(sizeof(IOSServices) / sizeof(IOSServices[0])))

// True when the services in Mask can't share the IO pages or the resources above, whatever handler would hold them.
static inline bool IOS_Collides(uint8_t Mask)
{
   const uint8_t NumClaims = sizeof(IOSClaims) / sizeof(IOSClaims[0]);
   for (uint8_t a = 0; a < NumClaims; a++)
   {
      const stcIOSClaim &A = IOSClaims[a];
      if (!(Mask & A.Service) || A.Mirror) continue;
      for (uint8_t b = a + 1; b < NumClaims; b++)
      {
         const stcIOSClaim &B = IOSClaims[b];
         if (!(Mask & B.Service) || B.Mirror || B.Service == A.Service || B.Page != A.Page) continue;
         if (A.Lo <= B.Hi && B.Lo <= A.Hi) return true;
      }
   }
   uint8_t Held = 0;
   for (uint8_t s = 0; s < IOS_NumServices; s++)
   {
      if (!(Mask & IOSServices[s].Bit)) continue;
      const uint8_t Exclusive = IOSServices[s].Resources;  // every resource here is held by one service at most
      if (Held & Exclusive) return true;
      Held |= Exclusive;
   }
   return false;
}

// ---- Which handler holds which set ---------------------------------------------------------------------------------------
// Indexed by a RegIOServiceBits mask. Existing handler numbers are kept (they are stored in EEPROM, eepAdNextIOHndlr), so a
// TDrive+REU chosen in an older build reads back as the same set.
static const uint8_t IOSHandler[IOS_AllServices + 1] =
{
#if defined(Fab04_TDrive) && defined(Fab04_REU)   // TR+
   IOH_None,            // -
   IOH_TDrive,          // TDrive
   IOH_Swiftlink,       //        Swift
   IOH_TDriveSwift,     // TDrive Swift
   IOH_REU,             //              REU
   IOH_TDriveREU,       // TDrive       REU
   IOH_Swiftlink_REU,   //        Swift REU
   IOH_TDriveSwiftREU,  // TDrive Swift REU
#else                                              // TR: no REU; the agent and SwiftLink fit the map but share no handler yet
   IOH_None,
   IOH_TDriveAgent,
   IOH_Swiftlink,
   IOS_NoHandler,
   IOS_NoHandler,
   IOS_NoHandler,
   IOS_NoHandler,
   IOS_NoHandler,
#endif
};

// The set of services a handler holds, or IOS_NoHandler when it is not one of the handlers above (MIDI, GeoRAM, the TR+'s
// TDrive Agent, a cartridge...).
static inline uint8_t IOS_MaskOf(uint8_t ioh)
{
   for (uint8_t m = 0; m <= IOS_AllServices; m++) if (IOSHandler[m] == ioh) return m;
   return IOS_NoHandler;
}

// A set the switches may select: a handler holds it and the map has no collision in it.
static inline bool IOS_Available(uint8_t Mask)
{
   return Mask <= IOS_AllServices && IOSHandler[Mask] != IOS_NoHandler && !IOS_Collides(Mask);
}

// wRegIOServices: the Special IO with service Bit switched, or Current when that set isn't available. A Special IO that is
// not a set of services (MIDI, GeoRAM...) counts as none: switching a service on replaces it.
static inline uint8_t IOS_Toggle(uint8_t Current, uint8_t Bit)
{
   uint8_t Mask = IOS_MaskOf(Current);
   if (Mask == IOS_NoHandler) Mask = 0;
   Mask ^= Bit & IOS_AllServices;
   return IOS_Available(Mask) ? IOSHandler[Mask] : Current;
}

// Sets of two or more services stay out of the a/A list, so it shows one TDrive entry in place of four.
static inline bool IOS_InList(uint8_t ioh)
{
   const uint8_t Mask = IOS_MaskOf(ioh);
   return Mask == IOS_NoHandler || (Mask & (Mask - 1)) == 0;
}

// rwRegNextIOHndlr written with Written while it held Old, LastSelectable being the end of the list. The settings page steps
// with Old+1 / Old-1 (keys a/A); a step goes to the next entry in the list, from where a set's first service stands. Any
// other value is taken as it is, with the wrap the list always had (the 'b' key's IOH_None).
static inline uint8_t IOS_Step(uint8_t Old, uint8_t Written, uint8_t LastSelectable)
{
   int8_t Dir;
   if      (Written == (uint8_t)(Old + 1)) Dir = 1;
   else if (Written == (uint8_t)(Old - 1)) Dir = -1;
   else if (Written & 0x80) return LastSelectable;
   else return (Written > LastSelectable) ? 0 : Written;

   uint8_t Pos;
   if (Old > LastSelectable) Pos = (Dir > 0) ? LastSelectable : 0;   // from outside the list: to its first or last entry
   else
   {
      const uint8_t Mask = IOS_MaskOf(Old);
      Pos = (Mask != IOS_NoHandler && (Mask & (Mask - 1))) ? IOSHandler[Mask & (uint8_t)-Mask] : Old;
   }
   for (uint16_t n = 0; n <= LastSelectable; n++)
   {
      if (Dir > 0) Pos = (Pos >= LastSelectable) ? 0 : Pos + 1;
      else         Pos = (Pos == 0) ? LastSelectable : Pos - 1;
      if (IOS_InList(Pos)) break;
   }
   return Pos;
}

// The set a program launched from the menu runs with when the default Special IO holds TDrive (TDriveSwift_Remap): the
// program's own services, TDrive, and for a SwiftLink program the default's REU too (a terminal may want both). A program
// paired with the REU alone doesn't get the default's SwiftLink: its NMI and receive queues would only cost it RAM.
static inline uint8_t IOS_LaunchMask(uint8_t PrefMask, uint8_t ProgMask)
{
   return ProgMask | riosTDrive | ((ProgMask & riosSwiftLink) ? (PrefMask & riosREU) : 0);
}

// rsstIOServices: "TDrive:On   Swift:Off  REU:-- " for the Special IO in Current (30 characters). "--": switching it would
// give a set that isn't available. Buf takes at least 31 bytes.
static inline char *IOS_Describe(char *Buf, uint8_t Current)
{
   uint8_t Mask = IOS_MaskOf(Current);
   if (Mask == IOS_NoHandler) Mask = 0;
   char *p = Buf;
   for (uint8_t s = 0; s < IOS_NumServices; s++)
   {
      const uint8_t Bit = IOSServices[s].Bit;
      for (const char *l = IOSServices[s].Label; *l; ) *p++ = *l++;
      *p++ = ':';
      const char *State = (Mask & Bit) ? "On " : IOS_Available(Mask ^ Bit) ? "Off" : "-- ";
      for (uint8_t c = 0; c < 3; c++) *p++ = State[c];
      if (s + 1u < IOS_NumServices) { *p++ = ' '; *p++ = ' '; }
   }
   *p = 0;   // always the same length, so it overwrites the last one on the C64 screen
   return Buf;
}

#endif // IOSERVICES_H
