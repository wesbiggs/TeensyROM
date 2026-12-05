// SPDX-License-Identifier: MIT

// TeensyCPU: RUN runs the C64's program on the Teensy. Source/C64/TeensyCPU ("BASIC with
// TeensyCPU" in the TR menu) puts a wedge in BASIC's statement loop that writes TCpuCmd_Run at
// RUN. Held, the C64's program runs in the ITCM copy of EmuBench.h's emulator from where the wedge caught it (EmuBenchResume): the C64's
// RAM is read a page at a time by DMA as the emulator first reads it, its keyboard, VIC, SID,
// color RAM and CIA2's port by DMA too, and what the program writes to them goes back to the C64
// as it runs. The run ends where the 6510 must take over (READY, an instruction the emulator does
// not run, or TCpuMaxNs); what is left of the program's writes is flushed, and the wedge restores
// the 6510 from the frame EmuBenchHandBack leaves. The C64 stays held for the whole run, and
// loop() with it: USB, TCP and the rest wait.
//
// The emulator, FTTransfer and FTLiveWrite are IOH_Debug.c's, which IOHandlers.h includes first:
// a second ITCM copy of the emulator would cost about 40 KB of RAM1.

void InitHndlr_TeensyCPU();
void IO1Hndlr_TeensyCPU(uint8_t Address, bool R_Wn);
void PollingHndlr_TeensyCPU();

stcIOHandlers IOHndlr_TeensyCPU =
{
  "TeensyCPU",             //Name of handler
  &InitHndlr_TeensyCPU,    //Called once at handler startup
  &IO1Hndlr_TeensyCPU,     //IO1 R/W handler
  NULL,                    //IO2 R/W handler
  NULL,                    //ROML Read handler, in addition to any ROM data sent
  NULL,                    //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_TeensyCPU, //Polled in main routine
  NULL,                    //called at the end of EVERY c64 cycle
};

#define TCpuReg_First  0xf0
enum TCpuRegs
{
   TCpuReg_Command = 0xf0,  // W: command, R: status
   TCpuReg_Result  = 0xf2,  // R: the last run's struct TCpuResult, $DEF2-$DEF7
   TCpuReg_Ident   = 0xff,  // R: TCpuIdent
};
#define TCpuIdent  'C'

enum TCpuCommands { TCpuCmd_Run = 1 };
enum TCpuStatuses { TCpuSt_Idle, TCpuSt_Busy, TCpuSt_Done, TCpuSt_Native, TCpuSt_BadCommand };

volatile uint8_t TCpuRegs[0x100 - TCpuReg_First];
volatile bool TCpuPending;

FLASHMEM void InitHndlr_TeensyCPU()
{
   memset((void *)TCpuRegs, 0, sizeof TCpuRegs);
   TCpuRegs[TCpuReg_Ident - TCpuReg_First] = TCpuIdent;
   TCpuPending = false;
}

static FLASHMEM uint8_t TCpuLiveRead(uint16_t Addr)
{
   uint8_t Value = 0xff;
   if (!FTTransfer(DMA_READ, Addr, &Value, 1) && FTLiveFailed < 0xffff) FTLiveFailed++;
   return Value;
}

static FLASHMEM bool TCpuFetchPage(uint8_t Page, uint8_t Out[256])
{
   if (FTTransfer(DMA_READ, Page << 8, Out, 256)) return true;
   if (FTLiveFailed < 0xffff) FTLiveFailed++;
   return false;
}

// TCpuSt_Native when the wedge is to run the program itself: nothing of it ran here
static FLASHMEM uint8_t TCpuService()
{
   struct TCpuResult Out;
   memset(&Out, 0, sizeof Out);
   uint8_t *Roms = (uint8_t *)malloc(0x4000);
   uint8_t Pal = 0;
   uint8_t Status = TCpuSt_Native;
   if (Roms && FTTransfer(DMA_READ, 0xa000, Roms, 0x2000) && FTTransfer(DMA_READ, 0xe000, Roms + 0x2000, 0x2000) &&
       FTTransfer(DMA_READ, 0x2a6, &Pal, 1))
   {
      FTLiveFailed = 0;
      FTBenchItcm::EmuBenchOptions Bus = { .Live = FTLiveWrite, .LiveRead = TCpuLiveRead, .Fetch = TCpuFetchPage };
      if (FTBenchItcm::TCpuRun(Roms, Pal ? 985248 : 1022727, &Bus, &Out)) Status = TCpuSt_Done;
      Out.DMAFailed = FTLiveFailed;
   }
   free(Roms);
   memcpy((uint8_t *)&TCpuRegs[TCpuReg_Result - TCpuReg_First], &Out, sizeof Out);
   return Status;
}

FLASHMEM void PollingHndlr_TeensyCPU()
{
   if (!TCpuPending || DMA_State != DMA_S_ActiveReady) return;  //not stopped yet: the next loop()
   TCpuPending = false;
   TCpuRegs[TCpuReg_Command - TCpuReg_First] = TCpuService();
   CloseDMA();
}

void IO1Hndlr_TeensyCPU(uint8_t Address, bool R_Wn)
{
   if (Address < TCpuReg_First) return;
   if (R_Wn)
   {
      DataPortWriteWaitLog(TCpuRegs[Address - TCpuReg_First]);
      return;
   }
   uint8_t Data = DataPortWaitRead();
   if (Address != TCpuReg_Command) return;
   if (Data != TCpuCmd_Run)
   {
      TCpuRegs[TCpuReg_Command - TCpuReg_First] = TCpuSt_BadCommand;
      return;
   }
   TCpuRegs[TCpuReg_Command - TCpuReg_First] = TCpuSt_Busy;
   TCpuPending = true;
   DMA_State = DMA_S_StartImmediate;
}
