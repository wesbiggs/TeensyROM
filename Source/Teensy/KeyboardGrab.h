// SPDX-License-Identifier: MIT

// The C64's keyboard, lent to the host: the 6510 is parked as Pause parks it, CIA 1 is set up for a
// keyboard scan, and every KeyboardGrab command scans the matrix once by DMA.  Letting go puts CIA 1
// back first, so the program goes on as after a pause and never sees the keys the host was given.
// Needs PerformDMA and what is around it in DMAControl.c, and isFrozen.
//
// What stays as after any pause: the CIA timers and the SID keep running, and an interrupt that came
// due meanwhile is taken on release.

enum : uint32_t
{
   KeyGrabTimeoutmS = 3000,  // the host has stopped asking for this long: it is gone, let the C64 go
   KeyGrabTries     = 20,    // 1 mS apart, for a program that has I/O banked out just now
   KeyGrabRasters   = 130,   // reads of $D012, two raster lines' worth
};

static struct
{
   bool Held;
   bool WasFrozen;           // paused before the grab, or by a pause during it: stays parked on release
   uint8_t PRA, DDRA, DDRB;  // the program's
   uint32_t AskedmS;
} KeyGrab;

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
   return DMA_State == DMA_S_TransferReady || DMA_State == DMA_S_TransferComplete;
}

// NULL, or why the C64 was left as it was.
FLASHMEM const char *KeyGrabStart()
{
   KeyGrab.WasFrozen = isFrozen;
   if (!isFrozen && DMA_State != DMA_S_DisableReady) return PSTR("The C64 bus is in use");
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
   const bool Restored = Cia1Write(0, KeyGrab.PRA) && Cia1Write(2, KeyGrab.DDRA) && Cia1Write(3, KeyGrab.DDRB);
   KeyGrab.Held = KeepC64Parked = false;
   isFrozen = KeyGrab.WasFrozen;
   if (isFrozen) return Restored;
   SetLEDOn;   // the pause flashes it
   return CloseDMA() && Restored;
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

// From SetUpMainMenuROM, which has taken /DMA down and resets the C64, CIA 1 with it.  After a pause or a
// grab DMA_State still says that the C64 is parked, and the next grab would find the bus in use.
FLASHMEM void KeyGrabForget()
{
   KeyGrab.Held = KeepC64Parked = false;
   if (C64IsParked()) DMA_State = DMA_S_DisableReady;
}

// A pause or its end from elsewhere, during a grab: what the C64 does on release.  False without a grab.
FLASHMEM bool KeyGrabTakesPause(bool Pause)
{
   if (KeyGrab.Held) KeyGrab.WasFrozen = Pause;
   return KeyGrab.Held;
}
