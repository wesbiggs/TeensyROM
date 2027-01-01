// SPDX-License-Identifier: MIT

// The C64's keyboard, lent to the host: the CPU is parked, CIA 1 is set up for a keyboard scan, and every
// KeyboardGrab command scans the matrix once by DMA.  Letting go puts CIA 1 back first, so the program goes
// on as after a pause and never sees the keys the host was given.
// Needs PerformDMA and what is around it in DMAControl.c, the IO handlers, HostIsC128 and isFrozen.
//
// The CPU is parked in a loop of its own (KeyboardPark.h), since RAM doesn't last while /DMA holds it for long.
// A C64 whose program can't be brought there is held by /DMA, as Pause does; a C128 is left alone.
//
// The CIA timers and the SID keep running, and an IRQ that came due meanwhile is taken on release.  An NMI
// of CIA 2's is lost, but not the ones after it.

enum : uint32_t
{
   KeyGrabTimeoutmS = 3000,  // the host has stopped asking for this long: it is gone, let the C64 go
   KeyGrabTries     = 20,    // 1 mS apart, for a program that has I/O banked out just now
   KeyGrabRasters   = 130,   // reads of $D012, two raster lines' worth
   KeyParkWaituS    = 2000,  // for the CPU to come by; it takes some 100 uS at most
   KeyParkTailuS    = 30,    // the last instructions on the program's stack, after they let /NMI go
};

static struct
{
   bool Held;
   bool InLoop;              // the CPU runs the park loop; otherwise /DMA holds it
   bool WasFrozen;           // paused before the grab, or by a pause during it: held on release
   uint8_t PRA, DDRA, DDRB;  // the program's
   uint32_t AskedmS;
} KeyGrab;

#include "KeyboardPark.h"

FLASHMEM bool HostIsC128();

// While a CPU comes or goes.  The ISR reads and writes these: RAM1.
static volatile uint8_t KeyPark[KeyPark_Len];
static volatile bool KeyParkLeaving, KeyParkArrived, KeyParkSpinning, KeyParkLeft;
static stcIOHandlers KeyParkIO, *KeyParkUnder;   // the IO handler with KeyParkIO2 in it, and the one it stands in for

static struct
{
   uint8_t Code[40], Len;      // the entry code
   uint16_t At, LoopAt;
   uint8_t Saved[40], NMI[2], SavedVector[2];
   uint8_t Low;                // of the vector that is replaced
   uint16_t VectorAt;          // which vector was taken: $0318 under a KERNAL, whose own is ROM, or $FFFA in RAM
   KeyParkWays Way;
} KeyParkNow;

FASTRUN void KeyParkIO2(uint8_t Address, bool R_Wn)
{
   const uint8_t At = Address - KeyPark_IO2;
   // Until the CPU is in the loop the program runs, with code or data of its own in IO2 (EasyFlash's RAM)
   if (!KeyParkLeaving && At == KeyPark_Arrived && !R_Wn && NMIIsAsserted) KeyParkArrived = true;
   else if (!KeyParkLeaving || At >= KeyPark_Len)
   {
      if (KeyParkUnder->IO2Hndlr != NULL) KeyParkUnder->IO2Hndlr(Address, R_Wn);
   }
   else if (R_Wn)
   {
      DataPortWriteWaitLog(KeyPark[At]);
      if (At == KeyPark_Spin) KeyParkSpinning = true;
   }
   else
   {
      KeyPark[At] = DataPortWaitRead();
      if (At == KeyPark_Left)
      {
         SetNMIDeassert;
         IOHandler[CurrentIOHandler] = KeyParkUnder;   // the program may be back in IO2 before thread mode is
         KeyParkLeft = true;
      }
   }
}

static FLASHMEM void KeyParkServe(bool On, bool Leaving = false)
{
   if (On)
   {
      KeyParkUnder = IOHandler[CurrentIOHandler];
      KeyParkIO = *KeyParkUnder;
      KeyParkIO.IO2Hndlr = &KeyParkIO2;
      KeyParkLeaving = Leaving;
      KeyParkArrived = KeyParkSpinning = KeyParkLeft = false;
      __asm__ volatile("" ::: "memory");
      IOHandler[CurrentIOHandler] = &KeyParkIO;
   }
   else IOHandler[CurrentIOHandler] = KeyParkUnder;
}

static FLASHMEM bool KeyParkWait(volatile bool &Flag)
{
   // Not a deadline: an REU transfer can hold the CPU, and this, for longer than all of it
   for (uint32_t Waits = KeyParkWaituS / 5; !Flag && Waits; Waits--) delayMicroseconds(5);
   return Flag;
}

// SwiftLink has /NMI down for a byte the program hasn't fetched: it takes no other edge until then
static FLASHMEM bool SwiftLinkNMI()
{
   return (CurrentIOHandler == IOH_Swiftlink || CurrentIOHandler == IOH_SwiftlinkLite) && (SwiftRegStatus & SwiftStatusIRQ);
}

// Which way in: from the NMI vector the CPU sees now, and what a stock KERNAL has there.  False if that
// can't be told: a C128 with I/O banked out just now, or a KERNAL that isn't known.
static FLASHMEM bool KeyParkFindWay(bool &BusOK)
{
   static const uint8_t C64Entry[] PROGMEM = { 0x78, 0x6C, 0x18, 0x03 };         // $FE43: SEI, JMP ($0318)
   static const uint8_t C128Entry[] PROGMEM = { 0x78, 0x48, 0x8A, 0x48, 0x98, 0x48, 0xAD, 0x00, 0xFF, 0x48,
                                                0xA9, 0x00, 0x8D, 0x00, 0xFF, 0x6C, 0x18, 0x03 };    // $FF05
   static const uint8_t C128Exit[] PROGMEM = { 0x68, 0x8D, 0x00, 0xFF, 0x68, 0xA8, 0x68, 0xAA, 0x68, 0x40 };   // $FF33
   uint8_t Vector[2], FE43[sizeof C64Entry], FF05[sizeof C128Entry], FF33[sizeof C128Exit], FF00, Mmu[12], Colors[15], Soft[2];
   const DMAStep Look[] = {
      { DMA_READ, 0xFFFA, Vector, 2 }, { DMA_READ, 0xFE43, FE43, sizeof FE43 }, { DMA_READ, 0xFF05, FF05, sizeof FF05 },
      { DMA_READ, 0xFF33, FF33, sizeof FF33 }, { DMA_READ, 0xFF00, &FF00, 1 }, { DMA_READ, 0xD500, Mmu, sizeof Mmu },
      { DMA_READ, 0xD020, Colors, sizeof Colors }, { DMA_READ, 0x0318, Soft, 2 } };
   BusOK = StepsDMA(Look, sizeof Look / sizeof Look[0], !KeyGrab.WasFrozen, KeyGrab.WasFrozen ? DMA_S_TransferReady : DMA_S_Parked, false);
   if (!BusOK) return false;

   const uint16_t NMI = Vector[0] | Vector[1] << 8;
   memcpy(KeyParkNow.NMI, Vector, 2);
   KeyParkNow.VectorAt = 0x0318;
   KeyParkNow.Low = Soft[0];
   if (NMI == 0xFF05 && !memcmp(FF05, C128Entry, sizeof FF05) && !memcmp(FF33, C128Exit, sizeof FF33))
   {
      KeyParkNow.Way = KeyParkC128Kernal;
      return true;
   }
   KeyParkNow.Way = KeyParkC64;
   // another KERNAL's entry: a write to $FFFA would only change the RAM under it, which can't be read
   if (NMI == 0xFE43) return !memcmp(FE43, C64Entry, sizeof FE43);
   KeyParkNow.VectorAt = 0xFFFA;
   KeyParkNow.Low = Vector[0];
   if (!HostIsC128()) return true;
   if (Mmu[0xB] == 0x20 && Mmu[0] == FF00)   // the MMU's version, and its copy of $FF00
   {
      KeyParkNow.Way = KeyParkC128Own;
      return true;
   }
   // C64 mode has no MMU to be seen, but then I/O must be: the VIC's colors read $F0 to $FF
   uint8_t All = 0xFF;
   for (uint8_t Color : Colors)
   {
      if (Color < 0xF0) return false;
      All &= Color;
   }
   return All != 0xFF;
}

// The bytes the way in replaced, the program running or the CPU waiting in IO2
static FLASHMEM bool KeyParkPutBack(bool Safe)
{
   auto &Now = KeyParkNow;
   const DMAStep Steps[] = { { DMA_WRITE, Now.At, Now.Saved, Now.Len }, { DMA_WRITE, Now.VectorAt, Now.SavedVector, 2 } };
   return StepsDMA(Steps, 2, Safe, DMA_S_Parked, false);
}

static FLASHMEM void KeyParkEndNMI()
{
   if (SwiftLinkNMI()) SetNMIAssert;   // for a byte that came meanwhile: the program needs this edge
   else SetNMIDeassert;
}

// The CPU into the loop.  The bus has to be ours: DMA_S_Parked with the program running, or held by /DMA.
static FLASHMEM bool KeyParkIn(bool &BusOK)
{
   if (SwiftLinkNMI()) { BusOK = true; return false; }
   if (!KeyParkFindWay(BusOK)) return false;
   auto &Now = KeyParkNow;
   Now.Len = KeyParkEntry(Now.Way, Now.VectorAt == 0xFFFA, Now.Low, Now.Code, Now.At, Now.LoopAt);
   uint8_t Vector[2] = { (uint8_t)Now.At, (uint8_t)(Now.At >> 8) }, NMI[2];
   // the CPU stands still from the look at $FFFA to the NMI, so it is the vector the NMI takes
   const DMAStep Steps[] = {
      { DMA_READ, 0xFFFA, NMI, 2 }, { DMA_READ, Now.At, Now.Saved, Now.Len }, { DMA_READ, Now.VectorAt, Now.SavedVector, 2 },
      { DMA_WRITE, Now.At, Now.Code, Now.Len }, { DMA_WRITE, Now.VectorAt, Vector, 2 } };
   KeyParkServe(true);
   BusOK = StepsDMA(Steps, 5, !KeyGrab.WasFrozen, DMA_S_Parked, true, Now.NMI);
   if (BusOK && memcmp(NMI, Now.NMI, 2))
   {  // the program has banked something since
      KeyParkServe(false);
      return false;
   }
   const bool There = BusOK && KeyParkWait(KeyParkArrived);
   KeyParkServe(false);
   if (There) return true;
   if (BusOK) KeyParkPutBack(true);
   KeyParkEndNMI();
   if (BusOK)
   {  // CIA 2 may have come due with /NMI down, and would then hold it down for good.  RAM if I/O is out.
      uint8_t Icr;
      const DMAStep Ack[] = { { DMA_READ, 0xDD0D, &Icr, 1 } };
      StepsDMA(Ack, 1, true, DMA_S_Parked, false);
   }
   return false;
}

// Out of the loop and back to the program.  False if the CPU isn't in the loop any more, or the bus is dead.
static FLASHMEM bool KeyParkOut()
{
   uint8_t Exit[KeyPark_Len], Next = KeyParkNow.LoopAt + 3;
   KeyParkExit(KeyParkNow.Way, Exit);
   for (uint32_t At = 0; At < sizeof Exit; At++) KeyPark[At] = Exit[At];
   KeyParkServe(true, true);
   bool Back = PerformDMA(DMA_WRITE, KeyParkNow.LoopAt + 1, &Next, 1, DMA_ADDR_INCREMENT) &&
               KeyParkWait(KeyParkSpinning) && KeyParkPutBack(false);
   if (Back)
   {
      KeyPark[KeyPark_Spin + 1] = KeyPark_IO2 + KeyPark_GoOn;
      Back = KeyParkWait(KeyParkLeft);
      delayMicroseconds(KeyParkTailuS);
   }
   KeyParkServe(false);
   KeyParkEndNMI();
   DMA_State = DMA_S_DisableReady;
   return Back;
}
static FLASHMEM bool Cia1Write(uint8_t Reg, uint8_t Value)
{
   return PerformDMA(DMA_WRITE, 0xDC00 + Reg, &Value, 1, DMA_ADDR_INCREMENT);
}

static FLASHMEM bool Cia1Read(uint8_t Reg, uint8_t &Value)
{
   return PerformDMA(DMA_READ, 0xDC00 + Reg, &Value, 1, DMA_ADDR_INCREMENT);
}

// $0001 still banks memory while the 6510 is parked, so $DC00 can be RAM.  $D012 tells: only the VIC's
// changes from one raster line to the next.
static FLASHMEM bool IOBankedIn(bool &BusOK)
{
   uint8_t Raster[KeyGrabRasters];
   BusOK = PerformDMA(DMA_READ, 0xD012, Raster, sizeof Raster, DMA_ADDR_FIXED);
   if (!BusOK) return false;
   for (uint32_t Num = 1; Num < sizeof Raster; Num++) if (Raster[Num] != Raster[0]) return true;
   return false;
}

// Reading $DC00 gives its pins, not what was written there.  With every pin an output they differ only
// where a joystick in port 2 pulls one low, and with every pin an input only the joystick is left.
// A bit the joystick hides is taken for 1, which is what a program leaves there between scans.
static FLASHMEM bool SaveCia1()
{
   uint8_t Driven, Joystick;
   if (!Cia1Read(2, KeyGrab.DDRA) || !Cia1Read(3, KeyGrab.DDRB) || !Cia1Write(3, 0x00) ||
       !Cia1Write(2, 0x00) || !Cia1Read(0, Joystick) ||
       !Cia1Write(2, 0xFF) || !Cia1Read(0, Driven)) return false;
   KeyGrab.PRA = Driven | (uint8_t)~Joystick;
   return true;
}

static FLASHMEM bool C64IsParked()
{
   return DMA_State == DMA_S_TransferReady || DMA_State == DMA_S_TransferComplete || DMA_State == DMA_S_Parked;
}

// The bus for the grab alone, with the program running.  Not while another DMA user has it or waits for it.
static MASKEDRUN bool ClaimBus()
{
   __disable_irq();
   const bool Free = DMA_State == DMA_S_DisableReady;
   if (Free) DMA_State = DMA_S_Parked;
   __enable_irq();
   return Free;
}

FLASHMEM bool KeyGrabEnd();

// NULL, or why the C64 was left as it was.
FLASHMEM const char *KeyGrabStart()
{
   KeyGrab.WasFrozen = isFrozen;
   KeyGrab.InLoop = false;
   bool Claimed = isFrozen;
   for (uint32_t Try = 0; Try < KeyGrabTries; Try++, delay(1))
   {
      if (isFrozen ? !C64IsParked() && !HoldC64() : !ClaimBus()) continue;
      Claimed = true;
      bool BusOK;
      if (KeyParkIn(BusOK))
      {
         KeyGrab.InLoop = KeyGrab.Held = KeepC64Parked = isFrozen = true;
         if (SaveCia1()) return NULL;
         KeyGrab.PRA = KeyGrab.DDRA = 0xFF;   // as the KERNAL has them
         KeyGrab.DDRB = 0;
         KeyGrabEnd();
         BusOK = false;
      }
      else if (isFrozen) HoldC64();   // it was let go for this
      else if (DMA_State == DMA_S_Parked) DMA_State = DMA_S_DisableReady;
      if (!BusOK) return PSTR("C64 bus not clocking, or DMA timed out");
   }
   if (!Claimed) return PSTR("The C64 bus is in use");
   if (HostIsC128()) return PSTR("The program can't be interrupted now");
   for (uint32_t Try = 0; Try < KeyGrabTries; Try++)
   {
      if (!C64IsParked() && !HoldC64()) return PSTR("C64 bus not clocking");
      KeepC64Parked = true;
      bool BusOK;
      const bool IO = IOBankedIn(BusOK);
      if (IO && SaveCia1())
      {
         KeyGrab.Held = isFrozen = true;
         return NULL;
      }
      KeepC64Parked = false;
      if (KeyGrab.WasFrozen && BusOK && !IO) return PSTR("Paused with I/O banked out");
      CloseDMA();
      if (!BusOK || IO) return PSTR("C64 bus not clocking, or DMA timed out");
      delay(1);
   }
   return PSTR("The program keeps I/O banked out");
}

// False when CIA 1 could not be put back; the C64 is let go all the same.
FLASHMEM bool KeyGrabEnd()
{
   if (!KeyGrab.Held) return true;
   // a transfer that timed out has given the bus up, but not the loop
   if (KeyGrab.InLoop && DMA_State == DMA_S_DisableReady) DMA_State = DMA_S_Parked;
   const bool Restored = Cia1Write(0, KeyGrab.PRA) && Cia1Write(2, KeyGrab.DDRA) && Cia1Write(3, KeyGrab.DDRB);
   KeyGrab.Held = KeepC64Parked = false;
   isFrozen = KeyGrab.WasFrozen;
   if (!isFrozen) SetLEDOn;   // the pause flashes it
   if (KeyGrab.InLoop)
   {
      KeyGrab.InLoop = false;
      const bool Back = KeyParkOut();
      return (!isFrozen || HoldC64()) && Back && Restored;
   }
   return (isFrozen || CloseDMA()) && Restored;
}

// The keys pressed: Cols by column PA0-PA7, row PBn in bit n.  A joystick in port 1 pulls its rows low
// whatever column is selected, so rows that are low with none selected are left out.
FLASHMEM bool KeyGrabScan(uint8_t *Cols)
{
   uint8_t Idle, Rows;
   if (!C64IsParked()) return false;
   if (!Cia1Write(0, 0xFF) || !Cia1Read(1, Idle)) return false;
   for (uint32_t Col = 0; Col < 8; Col++)
   {
      if (!Cia1Write(0, ~(1 << Col)) || !Cia1Read(1, Rows)) return false;
      Cols[Col] = Idle & ~Rows;
   }
   return Cia1Write(0, 0xFF);
}

// From loop() while the C64 is paused
FLASHMEM void KeyGrabCheckHost()
{
   if (KeyGrab.Held && millis() - KeyGrab.AskedmS > KeyGrabTimeoutmS) KeyGrabEnd();
}

// From ReleaseC64ForReset: the reset sets CIA 1 up anew, so what was saved is not put back.
FLASHMEM void KeyGrabForget()
{
   if (KeyGrab.InLoop) SetNMIDeassert;
   KeyGrab.Held = KeyGrab.InLoop = KeepC64Parked = false;
}

// A pause or its end from elsewhere, during a grab: what the C64 does on release.  False without a grab.
FLASHMEM bool KeyGrabTakesPause(bool Pause)
{
   if (KeyGrab.Held) KeyGrab.WasFrozen = Pause;
   return KeyGrab.Held;
}
