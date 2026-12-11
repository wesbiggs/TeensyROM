// TDrive KERNAL (IOH_TDrive.c) and the REU (IOH_REU.c) in one Multi IO set (IOH_MultiIO.c), TeensyROM+ only:
//   IO2 $DF00-$DF7F -> REU registers (11 registers, repeated every 32 bytes as on a real 1764/1750, but only 4 times)
//   IO2 $DF80-$DFFF -> TDrive 128-byte window
// and the bus snoop the two share. Multi IO calls IO2Hndlr_TDriveREU for the REU's registers when TDrive KERNAL is in the set.
// The TDrive state is plain static (DTCM), never DMAMEM: RAM2 statics shrink the heap the REU takes its banks from (before
// 0.9.0.53 ~9.4 KB of them left every REU, the plain one too, at 256 KB).
// Included from IOHandlers.h after IOH_TDrive.c and IOH_REU.c (unity build, compiled as C++).

void IO2Hndlr_TDriveREU(uint8_t Address, bool R_Wn);

// fBusSnoop is one pointer, and both sides want it: KernalCheck serves the replacement KERNAL on every cycle, and an REU command
// that waits for a write to $FF00 points it at REU_FF00_W_Check, which sets it to NULL when the transfer starts. Either would
// stop the KERNAL being served. So after every REU register access the hook is put back: while a $FF00 trigger is armed,
// TDREU_Snoop watches for it and otherwise runs the snoop that was there before (KernalCheck); after the trigger, or once an
// immediate command has cleared the hook, that snoop is back on its own.
static bool (*tdReuBase)(uint16_t Address, bool R_Wn) = NULL;   // the snoop the REU displaced (KernalCheck)

FASTRUN bool TDREU_Snoop(uint16_t Address, bool R_Wn)
{
   if (Address == 0xff00 && !R_Wn)
   {
      bool Skip = REU_FF00_W_Check(Address, R_Wn);   // starts the transfer (sets fBusSnoop = NULL)
      fBusSnoop = tdReuBase;
      return Skip;
   }
   return tdReuBase != NULL && tdReuBase(Address, R_Wn);
}

FASTRUN void IO2Hndlr_TDriveREU(uint8_t Address, bool R_Wn)
{
   if (Address & VIO_WIN_OFS)
   {
      IO2Hndlr_TDrive(Address, R_Wn);
      return;
   }
   if (R_Wn) { IO2Hndlr_REU(Address, R_Wn); return; }   // a read never arms or clears the trigger
   bool (*Prev)(uint16_t, bool) = fBusSnoop;
   // while armed, IO2Hndlr_REU is shown its own hook, so a write that leaves the trigger alone or re-arms it hands REU_FF00_W_Check
   // back and stays armed below; shown TDREU_Snoop, every register write while armed would drop the trigger
   if (Prev == &TDREU_Snoop) fBusSnoop = &REU_FF00_W_Check;
   else tdReuBase = Prev;                             // not armed: what to go back to
   IO2Hndlr_REU(Address, R_Wn);
   fBusSnoop = (fBusSnoop == &REU_FF00_W_Check) ? &TDREU_Snoop   // armed: watch for $FF00, keep serving the KERNAL meanwhile
                                                 : tdReuBase;    // not armed, or cleared by an immediate start
}
