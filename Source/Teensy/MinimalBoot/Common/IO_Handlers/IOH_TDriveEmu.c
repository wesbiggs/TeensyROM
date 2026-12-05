// MIT License
//
// TDrive BASIC Emu (experimental, TR+ only): BASIC and the TDrive KERNAL run on the Teensy's 6502
// (BasicAccel/BasicEmu.h), with the C64 held by DMA for as long as the mode runs. The RAM is the
// copy here; I/O ($D000-$DFFF) is the real C64's, one DMA cycle an access, except the TDrive
// mailbox and window, which BasicAccel/TDriveEmu.h answers from C. So a LOAD or SAVE on TDrive's
// devices never leaves the emulator. tools/basic-accel/emu_tdrive.c runs the same logic on the
// host, against a model of the C64.
//
// The launch is a TDrive one (KERNALPreStart: TD_IsKernalHandler): PreStart patches the KERNAL
// into KernalBin and sets the drive up, and the menu probes the bus. Once the C64 has left the
// launch handshake, the first poll holds it, reads its BASIC ROM, the character ROM the menu
// copied to $C000 (DMA cannot read the ROM itself) and the program the menu loaded, and boots the
// emulator from the reset vector. At the first READY. the program is put back at
// $0801 and RUN typed.
//
// The jiffy IRQ is timed here from CIA1 timer A's latch, at the measured bus clock: the real CIA
// counts too, but its IRQ line reaches only the held 6510. A read of $DC0D clears the real flag
// and ours. Video is flushed to the real RAM from the dirty bitmap every TDE_FlushuS.
//
// The emulator runs from the main loop, in slices of TDE_SliceuS, so USB, TCP and the drive's
// write-back keep running. Anything else that wants DMA meanwhile (a remote poke, the REU) does
// not get it. It leaves for the TR menu as the TDrive handler does: the button, or a SYS 64738
// (VIO_MENU), which ends in SetUpMainMenuROM and TDriveEmu_Stop.

namespace FTBenchItcm   // IOH_Debug.c's emulator in ITCM, whose bus answers to TDEmuLive
{
#undef BASIC_EMU_FN
#define BASIC_EMU_FN  FLASHMEM   // set-up and mailbox work, not the 6502 loop: no need for ITCM
#include "../../../BasicAccel/TDriveEmu.h"
}
using namespace FTBenchItcm;

extern uint8_t MeasuredVidStd;  // MachineDetect.h, included after the handlers

void InitHndlr_TDriveEmu();
void PollingHndlr_TDriveEmu();

stcIOHandlers IOHndlr_TDriveEmu =
{
  "TDrive BASIC Emu",       //Name of handler (IOHNameLength max)
  &InitHndlr_TDriveEmu,     //Called once at handler startup
  NULL,                     //IO1 R/W handler: the mailbox is answered in the emulator
  NULL,                     //IO2 R/W handler
  NULL,                     //ROML Read handler, in addition to any ROM data sent
  NULL,                     //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_TDriveEmu,  //Polled in main routine: runs the 6502
  NULL,                     //called at the end of EVERY c64 cycle
};

#define TDE_SliceuS    1000     // the 6502's share of each main loop pass
#define TDE_RunCycles  256      // between checks of the IRQ timer and the slice's end
#define TDE_FlushuS    20000    // the screen as the C64 shows it, at 50 Hz
#define TDE_CharCopy   0xc000   // where the menu copied the character ROM (MainMenu.asm, CharRomCopy)

enum TDEStates { TDE_Off, TDE_Waiting, TDE_Running };

static uint8_t   tdeState = TDE_Off;
static Cpu6502   tdeCpu;
static uint8_t  *tdeProgram = NULL;  // what the menu launched, from $0801, until the first READY.
static uint16_t  tdeProgramLen;
static uint8_t   tdeCia[16];         // CIA1 as written
static uint8_t   tdeIcr, tdeIcrMask; // timer A's flag and mask bit, as the emulated KERNAL sees them
static uint32_t  tdeIrqAtuS, tdeFlushAtuS;
static bool      tdeDid;             // a mailbox command was answered in this poll
static bool      tdeHeld = false;    // HoldC64 succeeded: DMA_State is ours until the reset into the menu

// RAM writes (the flush) and color RAM go out in runs: DMA costs a few cycles to start
static uint8_t   tdeRun[256];
static uint16_t  tdeRunAt, tdeRunLen;

FLASHMEM static void TDE_Fail(const char *Why)
{
   Serial.printf("TDrive BASIC Emu: %s (PC $%04x), back to the menu\n", Why, tdeCpu.PC);
   tdeState = TDE_Off;
   TDEmuLive = false;
   BtnPressed = true;
}

FLASHMEM static bool TDE_Dma(DMA_Trans_RnW RnW, uint16_t Addr, uint8_t *Buf, uint32_t Len)
{
   SetUpDMA(RnW, Addr, Buf, Len, DMA_ADDR_INCREMENT);
   DMA_State = DMA_S_TransferReady;
   if (FinishDMA()) return true;
   TDE_Fail(RnW == DMA_READ ? "a DMA read failed" : "a DMA write failed");
   return false;
}

FLASHMEM static void TDE_RunOut()
{
   if (!tdeRunLen) return;
   if (tdeState == TDE_Running) TDE_Dma(DMA_WRITE, tdeRunAt, tdeRun, tdeRunLen);
   tdeRunLen = 0;
}

FLASHMEM static uint32_t TDE_TimerAuS()
{
   uint32_t Latch = tdeCia[4] | tdeCia[5] << 8;
   uint32_t Hz = MeasuredVidStd == rvtcNTSC ? NTSCBusFreq : PALBusFreq;
   return (uint32_t)(((uint64_t)Latch + 1) * 1000000u / Hz);
}

FLASHMEM static void TDE_IrqUpdate()
{
   if (tdeCia[0xe] & 1)
   {
      uint32_t Now = micros();
      if ((int32_t)(Now - tdeIrqAtuS) >= 0)
      {
         tdeIcr |= 1;
         uint32_t Period = TDE_TimerAuS();
         tdeIrqAtuS += Period;
         if ((int32_t)(Now - tdeIrqAtuS) >= 0) tdeIrqAtuS = Now + Period;  // a slice ran long: no burst of IRQs to catch up
      }
   }
   TDEmuIrq = tdeIcr & tdeIcrMask & 1;
}

FLASHMEM uint8_t TDEmu_BusRead(uint16_t Addr)
{
   uint8_t Value;
   if (TDriveEmuRead(Addr, &Value)) return Value;
   TDE_RunOut();
   if (tdeState != TDE_Running || !TDE_Dma(DMA_READ, Addr, &Value, 1)) return 0xff;
   if ((Addr & 0xff0f) == 0xdc0d)
   {
      Value = (uint8_t)((Value & 0x7e) | (tdeIcr & 1) | (TDEmuIrq ? 0x80 : 0));
      tdeIcr = 0;
      TDEmuIrq = false;
   }
   return Value;
}

FLASHMEM void TDEmu_BusWrite(uint16_t Addr, uint8_t Value)
{
   int Ours = TDriveEmuWrite(Addr, Value);
   if (Ours)
   {
      if (Ours == 2) tdeDid = true;
      return;
   }
   if (tdeState != TDE_Running) return;
   if (Addr < 0xd000 || Addr >= 0xe000 || (Addr >= 0xd800 && Addr < 0xdc00))
   {
      if (tdeRunLen && (tdeRunAt + tdeRunLen != Addr || tdeRunLen == sizeof tdeRun)) TDE_RunOut();
      if (!tdeRunLen) tdeRunAt = Addr;
      tdeRun[tdeRunLen++] = Value;
      return;
   }
   TDE_RunOut();
   TDE_Dma(DMA_WRITE, Addr, &Value, 1);
   if ((Addr & 0xff00) != 0xdc00) return;
   uint8_t R = Addr & 0x0f;
   if (R == 0xd)
   {
      if (Value & 0x80) tdeIcrMask |= Value & 0x1f;
      else tdeIcrMask &= (uint8_t)~(Value & 0x1f);
   }
   else tdeCia[R] = Value;
   if ((R == 0xe && (Value & 0x11)) || (R == 0x5 && !(tdeCia[0xe] & 1))) tdeIrqAtuS = micros() + TDE_TimerAuS();
   TDEmuIrq = tdeIcr & tdeIcrMask & 1;
}

FLASHMEM void TDriveEmu_Stop()
{
   TDEmuLive = false;
   tdeState = TDE_Off;
   tdeRunLen = 0;
   free(BasicEmuHeap);
   BasicEmuHeap = NULL;
   free(tdeProgram);
   tdeProgram = NULL;
   if (tdeHeld) DMA_State = DMA_S_DisableReady;   // SetUpMainMenuROM dropped /DMA itself
   tdeHeld = false;
}

FLASHMEM void InitHndlr_TDriveEmu()
{
   if (tdProbing)                   // as InitHndlr_TDrive: a probe the menu did not finish
   {
      tdProbing = false;
      TD_LoadDevices();
      vio_arm_scan(vio);
      vio_publish_devices(vio);
   }
   TD_AltButtonInit();
   tdDrivePoll = &PollingHndlr_TDriveEmu;
   TDriveEmu_Stop();                // nothing held: a launch starts from the TR menu
   tdeState = TDE_Waiting;          // the C64 is still in the launch handshake
}

// The C64 held: its BASIC ROM and the program the menu loaded, then the emulator from reset
FLASHMEM static void TDE_Start()
{
   if (vio == NULL || !vioReady || !KernalLoaded)
   {
      Serial.println("TDrive BASIC Emu: no TDrive KERNAL to run (see the lines above), the C64 runs on");
      tdeState = TDE_Off;
      return;
   }
   BasicEmuHeap = (BasicEmuState *)malloc(sizeof(BasicEmuState));
   uint8_t *Basic = (uint8_t *)malloc(0x3000);  // and the character ROM after it
   if (!BasicEmuHeap || !Basic)
   {
      free(Basic);
      TDE_Fail("out of memory");
      return;
   }
   if (!HoldC64())
   {
      free(Basic);
      TDE_Fail("could not hold the C64");
      return;
   }
   tdeHeld = true;
   tdeState = TDE_Running;          // TDE_Dma's reads are live from here
   uint8_t Zp[4];                   // TXTTAB, VARTAB
   uint8_t *Chargen = NULL;
   bool Ok = TDE_Dma(DMA_READ, 0xa000, Basic, 0x2000) && TDE_Dma(DMA_READ, 0x2b, Zp, sizeof Zp);
   if (Ok)
   {
      uint16_t Start = Zp[0] | Zp[1] << 8, End = Zp[2] | Zp[3] << 8;
      Chargen = End <= TDE_CharCopy ? Basic + 0x2000 : NULL;   // a program over the copy leaves the emulator's blank
      Ok = !Chargen || TDE_Dma(DMA_READ, TDE_CharCopy, Chargen, 0x1000);
      if (Ok && Start == 0x801 && End > 0x803 && End <= 0xa000)
      {
         tdeProgramLen = End - 0x801;
         tdeProgram = (uint8_t *)malloc(tdeProgramLen);
         Ok = tdeProgram && TDE_Dma(DMA_READ, 0x801, tdeProgram, tdeProgramLen);
      }
   }
   if (!Ok)
   {
      free(Basic);
      if (tdeState == TDE_Running) TDE_Fail("could not read the program");
      return;
   }
   if (!Chargen) Serial.println("TDrive BASIC Emu: the program covers the character ROM's copy; the emulator's is blank");
   BasicEmuInit(NULL, Basic, KernalBin, Chargen, (1u << BasicEmuHook_Count) - 1);
   free(Basic);
   if (!TDriveEmuSetPal(BasicEmu.Kernal, MeasuredVidStd != rvtcNTSC))
      Serial.println("TDrive BASIC Emu: the KERNAL's PAL test is not the stock one; left as it is");
#ifdef Fab04_TDriveDMALoad
   vio_set_dma(vio, TDriveEmuDmaWrite, TDriveEmuDmaRead, NULL, tdDmaBuf, sizeof tdDmaBuf);
#endif
   TDriveEmu.V = vio;
   TDriveEmu.Commands = 0;
   memset(tdeCia, 0, sizeof tdeCia);
   tdeIcr = tdeIcrMask = 0;
   tdeFlushAtuS = micros();
   TDriveEmuReset(&tdeCpu);
   TDEmuLive = true;
   Serial.printf("TDrive BASIC Emu: running, %u bytes of program\n", tdeProgram ? tdeProgramLen : 0);
}

FLASHMEM static void TDE_Slice()
{
   uint32_t Began = micros();
   while (tdeState == TDE_Running && micros() - Began < TDE_SliceuS)
   {
      TDE_IrqUpdate();
      Cpu6502Stop Stop = BasicEmuRun(&tdeCpu, tdeCpu.Cycles + TDE_RunCycles);
      if (Stop == Cpu6502_Jam && tdeCpu.PC == TDRIVE_EMU_MAIN)
      {
         if (tdeProgram && TDriveEmuWaiting())
         {
            TDriveEmuPutProgram(tdeProgram, tdeProgramLen);
            TDriveEmuType("RUN");
            free(tdeProgram);
            tdeProgram = NULL;
         }
         TDriveEmuStepMain(&tdeCpu);
      }
      else if (Stop != Cpu6502_Budget) TDE_Fail(Stop == Cpu6502_Jam ? "the 6502 met a JAM" : "the 6502 met ANE or LXA, which it does not run");
   }
   if (tdeState == TDE_Running && micros() - tdeFlushAtuS >= TDE_FlushuS)
   {
      BasicEmuFlushVideo();
      tdeFlushAtuS = micros();
   }
   TDE_RunOut();
}

FLASHMEM void PollingHndlr_TDriveEmu()
{
   if (tdeState == TDE_Waiting && fBusSnoop != &HandshakeSnoop) TDE_Start();
   tdeDid = false;
   if (tdeState == TDE_Running) TDE_Slice();
   if (vio != NULL) TD_PollCommon(tdeDid);
}
