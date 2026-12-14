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
// not get it.
//
// Once booted, the C64's own 6510 is parked in a loop in its RAM (TDE_Park) and the bus is taken
// only for each transfer: a held C64 runs RAM accesses on an address bus nobody drives, which on
// some machines writes one DRAM row's cells into another, while a running 6510 drives every one. It leaves for the TR menu as the TDrive handler does: the button, or a SYS 64738
// (VIO_MENU), which ends in SetUpMainMenuROM and TDriveEmu_Stop.

namespace FTBenchItcm   // IOH_Debug.c's emulator in ITCM, whose bus answers to TDEmuLive
{
#undef BASIC_EMU_FN
#define BASIC_EMU_FN  FLASHMEM   // set-up and mailbox work, not the 6502 loop: no need for ITCM
#include "../../../BasicAccel/TDriveEmu.h"
}
using namespace FTBenchItcm;

extern uint8_t MeasuredVidStd;  // MachineDetect.h, included after the handlers
extern uint8_t *XferImage;      // IOH_TeensyROM.c: the file the menu streamed to the C64
extern uint32_t XferSize;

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
// While the 6502 has I set, a slice runs on to this. Code timed against a CIA or the raster sets
// I, and the real chips count on through the main loop's pass, which the timed span then bills
// to the 6502, as in MEGA65's instruction timing benchmark, which times each opcode. Longer would
// stall USB, TCP and the drive's write-back for as long.
#define TDE_SliceSEIuS 20000
// Between checks of the IRQ timer and the slice's end, each a return from Cpu6502Run and two
// micros(); an IRQ waits up to this many 6502 cycles, ~35 uS of code that touches no I/O.
#define TDE_RunCycles  2048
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
static bool      tdeHeld = false;    // the C64 is held: DMA_State is ours until it is let go
static bool      tdeParked = false;  // its 6510 runs the park loop: each transfer holds it, then lets it go

// The park loop: an NMI goes through the KERNAL's $FE43 (SEI, JMP ($0318)) to TDE_ParkAt, which
// counts itself in at TDE_ParkFlag and then reads its own JMP and nothing else, so an immediate
// hold always stops it on a read. The VIC never sees $1000-$1FFF of banks 0 and 2, so the video
// flush never writes it. A later NMI (RESTORE) comes back to the same loop.
#define TDE_ParkOn    1         // 0 to hold the C64 for the whole run, as before
#define TDE_ParkAt    0x1ff0
#define TDE_ParkFlag  0x1fff
static const uint8_t tdeParkLoop[] = { 0xee, TDE_ParkFlag & 0xff, TDE_ParkFlag >> 8, 0x4c, (TDE_ParkAt + 3) & 0xff, (TDE_ParkAt + 3) >> 8 };
static const uint8_t tdeNmiEntry[] = { 0x78, 0x6c, 0x18, 0x03 };

// RAM writes (the flush) and color RAM go out in runs: DMA costs a few cycles to start
static uint8_t   tdeRun[256];
static uint16_t  tdeRunAt, tdeRunLen;

// Where a command's time goes, from TDRIVE_EMU_LINE, where it starts, to READY. (TDRIVE_EMU_MAIN):
// printed to USB serial when it took TDE_ProfMinmS or more. Times are ARM cycles (ARM_DWT_CYCCNT).
#define TDE_ProfMinmS  100
enum TDEProfIn { TDE_InSlice, TDE_InRun, TDE_InFlush };
static struct {
   bool On;
   uint8_t In;                         // TDE_InSlice, TDE_InRun or TDE_InFlush
   uint32_t StartuS;
   uint64_t Cycles, Instructions;      // the 6502's, at the start
   uint64_t Slice, Run, Flush;         // in TDE_Slice, in BasicEmuRun, in BasicEmuFlushVideo
   uint64_t Dma[3];                    // in DMA, by In
   uint32_t Reads, Writes, Batches, BatchBytes, Irqs, IrqsLate;
} tdeProf;

static const char tdeHookNames[BasicEmuHook_Count][10] PROGMEM = {
   "FADDT", "FSUBT", "FMULTT", "FDIVT", "FADD", "FSUB", "FMULT", "FDIV",
   "FIN", "QINT", "AYINT", "POLY1", "POLY2", "LOG", "SIN", "COS", "VarSearch", "AryScan", "UMULT", "MOVFM", "MOVMF", "PTRGET", "CHRGET",
};

FLASHMEM static void TDE_Fail(const char *Why)
{
   Serial.printf("TDrive BASIC Emu: %s (PC $%04x), back to the menu\n", Why, tdeCpu.PC);
   tdeState = TDE_Off;
   TDEmuLive = false;
   BtnPressed = true;
}

// While a slice runs, isrPHI2 is masked at its pin (FTPhi2). Between transfers it has nothing to
// do, yet its waits for RWn and the PLA alone are nS_RWnReady + nS_PLAprop of every ~1 uS cycle,
// taken from the 6502 and the hooks alike. It is
// unmasked for each transfer and between slices, so the main loop, the drive and the way back to
// the menu see it as ever.
#define TDE_MaskPhi2  1   // 0 to leave isrPHI2 running, to tell the masking's effects from the rest

FLASHMEM static void TDE_Phi2(bool On)
{
   if (TDE_MaskPhi2) FTPhi2(On);
}

FLASHMEM static bool TDE_Dma(DMA_Trans_RnW RnW, uint16_t Addr, uint8_t *Buf, uint32_t Len)
{
   uint32_t Began = ARM_DWT_CYCCNT;
   const bool Masked = FTPhi2Off;
   TDE_Phi2(true);
   bool Ok;
   SetUpDMA(RnW, Addr, Buf, Len, DMA_ADDR_INCREMENT);
   if (tdeParked)
   {
      DMA_State = DMA_S_StartDriven;
      Ok = WaitForDMAState(DMA_S_DisableReady, DMATransferCeilingmS(Len));
   }
   else
   {
      DMA_State = DMA_S_TransferReady;
      Ok = FinishDMA();
   }
   if (Masked) TDE_Phi2(false);
   uint32_t Took = ARM_DWT_CYCCNT - Began;
   tdeProf.Dma[tdeProf.In] += Took;
   if (RnW == DMA_READ) tdeProf.Reads++;
   else if (Len == 1) tdeProf.Writes++;
   else
   {
      tdeProf.Batches++;
      tdeProf.BatchBytes += Len;
   }
   if (Ok) return true;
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
         tdeProf.Irqs++;
         uint32_t Period = TDE_TimerAuS();
         tdeIrqAtuS += Period;
         if ((int32_t)(Now - tdeIrqAtuS) >= 0)  // a slice ran long: no burst of IRQs to catch up
         {
            tdeIrqAtuS = Now + Period;
            tdeProf.IrqsLate++;
         }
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

FLASHMEM bool TDriveEmu_Running() { return TDEmuLive && tdeState == TDE_Running; }

// The remote protocol's memory commands, while the emulated 6502 runs BASIC: the C64's RAM is the
// emulator's copy, which flushes what is written here to the C64 and would overwrite what DMA put
// there. RAM and ROM read as the emulated port maps them, and I/O, where it maps it in, is the C64's
// chips. False when the mode is not running, for the caller's own DMA; else *Ok says how it went.
FLASHMEM bool TDriveEmu_RemoteMem(bool Write, uint16_t Addr, uint8_t *Buf, uint32_t Len, bool *Ok)
{
   if (!TDriveEmu_Running()) return false;
   *Ok = true;
   for (uint32_t i = 0; i < Len && *Ok; i++)
   {
      uint16_t At = (uint16_t)(Addr + i);
      if (!BasicEmu.ReadMap[At >> 8])   // I/O
      {
         TDE_RunOut();
         *Ok = TDE_Dma(Write ? DMA_WRITE : DMA_READ, At, &Buf[i], 1);
         if (Write) BasicEmu.IoLast[At - 0xd000] = Buf[i];
      }
      else if (!Write) Buf[i] = BasicEmu.ReadMap[At >> 8][At & 0xff];
      else if (At >= 2)  // $00/$01 are the port's in the copy; DMA would reach the RAM under it
      {
         BasicEmu.Ram[At] = Buf[i];
         BasicEmuMarkDirty(At);
      }
   }
   return true;
}

FLASHMEM __attribute__((noinline)) void TDriveEmu_Stop()  // noinline: BasicEmu.h, BasicEmuHeapP
{
   TDE_Phi2(true);
   TDEmuLive = false;
   tdeState = TDE_Off;
   tdeRunLen = 0;
   free(BasicEmuHeap);
   BasicEmuHeap = NULL;
   free(tdeProgram);
   tdeProgram = NULL;
   if (tdeHeld) DMA_State = DMA_S_DisableReady;   // SetUpMainMenuROM dropped /DMA itself
   tdeHeld = tdeParked = false;
   tdeProf.On = false;               // a command the way out cut short: its profile is not the next run's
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

// The held C64's 6510 into the park loop, and the C64 let go. Left held, as before the park
// loop, if the KERNAL does not take an NMI the stock way or the loop never counts itself in.
FLASHMEM static bool TDE_Park()
{
   if (!TDE_ParkOn) return true;
   if (KernalBin[0x1ffa] != (0xfe43 & 0xff) || KernalBin[0x1ffb] != 0xfe43 >> 8 ||
       memcmp(KernalBin + 0x1e43, tdeNmiEntry, sizeof tdeNmiEntry))
   {
      Serial.println("TDrive BASIC Emu: the KERNAL's NMI entry is not the stock one; the C64 stays held");
      return true;
   }
   uint8_t Vector[2] = { TDE_ParkAt & 0xff, TDE_ParkAt >> 8 }, Flag = 0;
   if (!TDE_Dma(DMA_WRITE, TDE_ParkAt, (uint8_t *)tdeParkLoop, sizeof tdeParkLoop) ||
       !TDE_Dma(DMA_WRITE, TDE_ParkFlag, &Flag, 1) || !TDE_Dma(DMA_WRITE, 0x0318, Vector, 2) ||
       !TDE_Dma(DMA_WRITE, 0xfffa, Vector, 2))   // RAM's own vector, for a KERNAL banked out
      return false;
   if (!CloseDMA())
   {
      TDE_Fail("could not let the C64 go");
      return false;
   }
   tdeHeld = false;
   SetNMIAssert;                     // on the running CPU: an edge seen while held may be lost
   delayMicroseconds(20);
   SetNMIDeassert;
   // The 6510 takes the NMI within an instruction; until it reaches the loop, an immediate hold
   // could land on a write, so the first look waits well past that.
   delayMicroseconds(200);
   tdeParked = true;
   for (uint32_t Began = millis(); !Flag && millis() - Began < 100; delayMicroseconds(500))
      if (!TDE_Dma(DMA_READ, TDE_ParkFlag, &Flag, 1)) return false;
   if (Flag) return true;
   tdeParked = false;
   Serial.println("TDrive BASIC Emu: the C64 did not reach the park loop; holding it");
   if (HoldC64())
   {
      tdeHeld = true;
      return true;
   }
   TDE_Fail("could not hold the C64");
   return false;
}

// The program as the C64's RAM holds it, against the file the menu streamed to it (XferImage), which
// stays in the Teensy's RAM: menu launches came out corrupted. A few bytes apart, the file's copy
// is used and the changes go to Serial; many, and the buffer has more likely been reused since.
#define TDE_CheckMaxFix  64
FLASHMEM static void TDE_CheckProgram()
{
   if (!XferImage || XferSize != tdeProgramLen + 2u || XferImage[0] != 0x01 || XferImage[1] != 0x08)
   {
      Serial.println("TDrive BASIC Emu: no copy of the launched file to check the program against");
      return;
   }
   const uint8_t *File = XferImage + 2;
   uint32_t Changed = 0;
   for (uint32_t i = 0; i < tdeProgramLen; i++)
   {
      if (tdeProgram[i] == File[i]) continue;
      if (Changed++ < 16) Serial.printf("  $%04lx: file $%02x, C64 $%02x\n", 0x801 + i, File[i], tdeProgram[i]);
   }
   if (!Changed) Serial.println("TDrive BASIC Emu: the program matches the launched file");
   else if (Changed <= TDE_CheckMaxFix)
   {
      Serial.printf("TDrive BASIC Emu: %lu of %u program bytes differ from the launched file; using the file's\n", Changed, tdeProgramLen);
      memcpy(tdeProgram, File, tdeProgramLen);
   }
   else Serial.printf("TDrive BASIC Emu: %lu of %u program bytes differ from the launched file; keeping the C64's\n", Changed, tdeProgramLen);
}

// The C64 held: its BASIC ROM and the program the menu loaded, then the emulator from reset
FLASHMEM static __attribute__((noinline)) void TDE_Start()  // noinline: BasicEmu.h, BasicEmuHeapP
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
         if (Ok) TDE_CheckProgram();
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
   TDriveEmuTrapLine();
   if (!TDE_Park()) return;
   TDEmuLive = true;
   Serial.printf("TDrive BASIC Emu: running, %u bytes of program, the C64 %s\n", tdeProgram ? tdeProgramLen : 0,
                 tdeParked ? "parked" : "held");
}

FLASHMEM static void TDE_ProfBegin()
{
   memset(&tdeProf, 0, sizeof tdeProf);
   memset(BasicEmu.HookCalls, 0, sizeof BasicEmu.HookCalls);
   memset(BasicEmu.HookNative, 0, sizeof BasicEmu.HookNative);
   memset(BasicEmu.HookTicksBy, 0, sizeof BasicEmu.HookTicksBy);
   BasicEmu.HookTicks = 0;
   BasicEmu.FinMemo.Hits = 0;
   tdeProf.On = true;
   tdeProf.StartuS = micros();
   tdeProf.Cycles = tdeCpu.Cycles;
   tdeProf.Instructions = tdeCpu.Instructions;
}

static FLASHMEM uint32_t TDE_ProfuS(uint64_t ArmCycles) { return (uint32_t)(ArmCycles / (F_CPU_ACTUAL / 1000000)); }

static FLASHMEM void TDE_ProfLine(const char *What, uint32_t uS, uint32_t WalluS)
{
   Serial.printf(PSTR("  %-34s %6lu.%01lu ms %3lu%%\n"), What, uS / 1000, uS / 100 % 10, (uint32_t)((uint64_t)uS * 100 / WalluS));
}

FLASHMEM static void TDE_ProfEnd()
{
   if (!tdeProf.On) return;
   tdeProf.On = false;
   uint32_t WalluS = micros() - tdeProf.StartuS;
   if (WalluS < TDE_ProfMinmS * 1000) return;
   uint64_t Cycles = tdeCpu.Cycles - tdeProf.Cycles;
   uint32_t C64Hz = MeasuredVidStd == rvtcNTSC ? 1022727 : 985248;
   uint32_t Speed10 = (uint32_t)(Cycles * 10000000 / C64Hz / WalluS);
   uint32_t SliceuS = TDE_ProfuS(tdeProf.Slice), RunuS = TDE_ProfuS(tdeProf.Run);
   uint32_t HookuS = TDE_ProfuS(BasicEmu.HookTicks), DmaRunuS = TDE_ProfuS(tdeProf.Dma[TDE_InRun]);
   const bool Masked = FTPhi2Off;
   struct FTBench Irq;
   TDE_Phi2(true);
   FTBenchIrq(&Irq);
   if (Masked) TDE_Phi2(false);
   uint32_t FlushuS = TDE_ProfuS(tdeProf.Flush), DmaSliceuS = TDE_ProfuS(tdeProf.Dma[TDE_InSlice]);
   // in millions: a half-hour run passes 2^32 of both
   Serial.printf(PSTR("TDrive BASIC Emu profile: %lu ms, %lu million 6502 cycles, %lu million instructions: %lu.%01lux a C64\n"),
                 WalluS / 1000, (uint32_t)(Cycles / 1000000), (uint32_t)((tdeCpu.Instructions - tdeProf.Instructions) / 1000000),
                 Speed10 / 10, Speed10 % 10);
   TDE_ProfLine(PSTR("the main loop, outside the emulator"), WalluS > SliceuS ? WalluS - SliceuS : 0, WalluS);
   TDE_ProfLine(PSTR("6502 emulation"), RunuS - HookuS - DmaRunuS, WalluS);
   TDE_ProfLine(PSTR("hooks"), HookuS, WalluS);
   TDE_ProfLine(PSTR("DMA from the 6502's I/O"), DmaRunuS, WalluS);
   TDE_ProfLine(PSTR("video flush, its DMA included"), FlushuS, WalluS);
   TDE_ProfLine(PSTR("DMA of writes left at a slice's end"), DmaSliceuS, WalluS);
   TDE_ProfLine(PSTR("the slice's own (IRQ timer, clock)"), SliceuS - RunuS - FlushuS - DmaSliceuS, WalluS);
   Serial.printf(PSTR("  isrPHI2 and the rest, unmasked with the C64 held: %u.%02u%% of the CPU, %u ns an entry\n"),
                 Irq.IrqPercent, Irq.IrqHundredths, Irq.IrqNs);
   Serial.printf(PSTR("  DMA: %lu reads, %lu writes, %lu batches of %lu bytes; IRQs %lu, %lu of them late\n"),
                 tdeProf.Reads, tdeProf.Writes, tdeProf.Batches, tdeProf.BatchBytes, tdeProf.Irqs, tdeProf.IrqsLate);
   const uint32_t Holds = tdeProf.Reads + tdeProf.Writes + tdeProf.Batches;
   if (tdeParked) Serial.printf(PSTR("  the C64 parked: %lu holds, %lu a second\n"), Holds, (uint32_t)((uint64_t)Holds * 1000000 / WalluS));
   for (int i = 0; i < BasicEmuHook_Count; i++)
   {
      uint32_t Calls = BasicEmu.HookCalls[i];
      if (!Calls) continue;
      uint32_t uS = TDE_ProfuS(BasicEmu.HookTicksBy[i]);
      uint32_t Ns = (uint32_t)(BasicEmu.HookTicksBy[i] * 1000 / (F_CPU_ACTUAL / 1000000) / Calls);
      Serial.printf(PSTR("  hook %-9s %7lu calls %6lu declined %6lu.%01lu ms %6lu ns a call\n"),
                    tdeHookNames[i], Calls, BasicEmu.HookNative[i], uS / 1000, uS / 100 % 10, Ns);
   }
   if (BasicEmu.HookCalls[BasicEmuHook_Fin])
      Serial.printf(PSTR("  FIN remembered: %lu of %lu calls\n"), BasicEmu.FinMemo.Hits, BasicEmu.HookCalls[BasicEmuHook_Fin]);
}

FLASHMEM static void TDE_Slice()
{
   uint32_t SliceAt = ARM_DWT_CYCCNT;
   uint32_t Began = micros();
   TDE_Phi2(false);
   while (tdeState == TDE_Running)
   {
      const uint32_t Ran = micros() - Began;
      if (Ran >= TDE_SliceuS && (!(tdeCpu.P & CPU6502_I) || Ran >= TDE_SliceSEIuS)) break;
      TDE_IrqUpdate();
      uint32_t RunAt = ARM_DWT_CYCCNT;
      tdeProf.In = TDE_InRun;
      Cpu6502Stop Stop = BasicEmuRun(&tdeCpu, tdeCpu.Cycles + TDE_RunCycles);
      tdeProf.In = TDE_InSlice;
      tdeProf.Run += ARM_DWT_CYCCNT - RunAt;
      if (Stop == Cpu6502_Jam && tdeCpu.PC == TDRIVE_EMU_LINE)
      {
         TDE_ProfBegin();
         TDriveEmuStep(&tdeCpu);
      }
      else if (Stop == Cpu6502_Jam && tdeCpu.PC == TDRIVE_EMU_MAIN)
      {
         TDE_ProfEnd();
         if (tdeProgram && TDriveEmuWaiting())
         {
            TDriveEmuPutProgram(tdeProgram, tdeProgramLen);
            TDriveEmuType("RUN");
            free(tdeProgram);
            tdeProgram = NULL;
         }
         TDriveEmuStep(&tdeCpu);
      }
      else if (Stop != Cpu6502_Budget) TDE_Fail(Stop == Cpu6502_Jam ? "the 6502 met a JAM" : "the 6502 met ANE or LXA, which it does not run");
   }
   if (tdeState == TDE_Running && micros() - tdeFlushAtuS >= TDE_FlushuS)
   {
      uint32_t FlushAt = ARM_DWT_CYCCNT;
      tdeProf.In = TDE_InFlush;
      BasicEmuFlushVideo();
      TDE_RunOut();
      tdeProf.In = TDE_InSlice;
      tdeProf.Flush += ARM_DWT_CYCCNT - FlushAt;
      tdeFlushAtuS = micros();
   }
   TDE_Phi2(true);
   TDE_RunOut();
   tdeProf.Slice += ARM_DWT_CYCCNT - SliceAt;
}

FLASHMEM void PollingHndlr_TDriveEmu()
{
   if (tdeState == TDE_Waiting && fBusSnoop != &HandshakeSnoop) TDE_Start();
   tdeDid = false;
   if (tdeState == TDE_Running) TDE_Slice();
   if (vio != NULL) TD_PollCommon(tdeDid);
}
