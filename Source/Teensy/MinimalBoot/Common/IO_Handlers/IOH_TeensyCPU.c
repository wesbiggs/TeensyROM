// MIT License
//
// TeensyCPU (experimental, TR+ only): the C64's CPU work runs on the Teensy. BASIC, the TDrive
// KERNAL and the programs they load run on the Teensy's 6502 (BasicAccel/BasicEmu.h), which
// accelerates it two ways: a fast core for any 6510 code, machine code included (Cpu6502.h, with
// its run cache), and BASIC's slow routines answered in C (the hooks in BasicEmu.h and
// CbmFloat.h). The RAM is the copy here; I/O ($D000-$DFFF) is the real C64's, one DMA cycle an
// access, except the TDrive mailbox and window, which BasicAccel/TeensyCPU.h answers from C. So a
// LOAD or SAVE on TDrive's devices never leaves the emulator. tools/basic-accel/emu_teensycpu.c
// runs the same logic on the host, against a model of the C64.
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
// and ours. Video is flushed to the real RAM from the dirty bitmap every TCPU_FlushuS.
//
// The emulator runs from the main loop, in slices of TCPU_SliceuS, so USB, TCP and the drive's
// write-back keep running. Anything else that wants DMA meanwhile (a remote poke, the REU) does
// not get it.
//
// Once booted, the C64's own 6510 is parked in a loop in its RAM (TCPU_Park) and the bus is taken
// only for each transfer: a held C64 runs RAM accesses on an address bus nobody drives, which on
// some machines writes one DRAM row's cells into another, while a running 6510 drives every one.
// It leaves for the TR menu as the TDrive handler does: the button, or a SYS 64738 (VIO_MENU),
// which ends in SetUpMainMenuROM and TeensyCPU_Stop.
//
// A program can move between the two CPUs (BasicAccel/TeensyCPUHandoff.h). One that asks for 1 MHz
// ($D030 bit 0 clear, or speed 0 at $D031), or sets up an interrupt only the real chips can deliver,
// goes back to the 6510 at its next instruction, with its RAM and registers: the mode is then
// TCPU_Native, the TDrive handlers answer the 6510's LOAD and SAVE, and a snoop on the bus watches
// for a write to $D030/$D031 that asks for speed again. Once that has held for TCPU_TakeoverDelayuS,
// the 6510 is parked again and its RAM and registers read back into the emulator.

namespace FTBenchItcm   // IOH_Debug.c's emulator in ITCM, whose bus answers to TCPULive
{
#undef BASIC_EMU_FN
#define BASIC_EMU_FN  FLASHMEM   // set-up and mailbox work, not the 6502 loop: no need for ITCM
#include "../../../BasicAccel/TeensyCPU.h"
#define TEENSY_CPU_TURBO_CONST PROGMEM
#include "../../../BasicAccel/TeensyCPUTurbo.h"
#define TEENSY_CPU_HANDOFF_CONST PROGMEM
#include "../../../BasicAccel/TeensyCPUHandoff.h"
}
using namespace FTBenchItcm;

extern uint8_t MeasuredVidStd;  // MachineDetect.h, included after the handlers
extern uint8_t *XferImage;      // IOH_TeensyROM.c: the file the menu streamed to the C64
extern uint32_t XferSize;

void InitHndlr_TeensyCPU();
void PollingHndlr_TeensyCPU();
void IO1Hndlr_TeensyCPU(uint8_t Address, bool R_Wn);
void IO2Hndlr_TeensyCPU(uint8_t Address, bool R_Wn);

stcIOHandlers IOHndlr_TeensyCPU =
{
  "TeensyCPU",       //Name of handler (IOHNameLength max)
  &InitHndlr_TeensyCPU,     //Called once at handler startup
  &IO1Hndlr_TeensyCPU,      //IO1 R/W handler: TDrive's mailbox, for the 6510 once a program is back on it
  &IO2Hndlr_TeensyCPU,      //IO2 R/W handler: TDrive's window then; the resume code ($DF50-$DF6F) while a program moves to the 6510
  NULL,                     //ROML Read handler, in addition to any ROM data sent
  NULL,                     //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_TeensyCPU,  //Polled in main routine: runs the 6502
  NULL,                     //called at the end of EVERY c64 cycle
};

#define TCPU_SliceuS    1000     // the 6502's share of each main loop pass
// While the 6502 has I set, a slice runs on to this. Code timed against a CIA or the raster sets
// I, and the real chips count on through the main loop's pass, which the timed span then bills
// to the 6502, as in MEGA65's instruction timing benchmark, which times each opcode. Longer would
// stall USB, TCP and the drive's write-back for as long.
#define TCPU_SliceSEIuS 20000
// Between checks of the IRQ timer and the slice's end, each a return from Cpu6502Run and two
// micros(); an IRQ waits up to this many 6502 cycles, ~35 uS of code that touches no I/O.
#define TCPU_RunCycles  2048
#define TCPU_FlushuS    20000    // the screen as the C64 shows it, at 50 Hz
#define TCPU_CharCopy   0xc000   // where the menu copied the character ROM (MainMenu.asm, CharRomCopy)

// The speed at launch, until a menu setting takes their place. TurboEnable mode answers $D030,
// $D031 and the SuperCPU pair; the default speed, TEENSY_CPU_TURBO_MAX, runs the 6502 ungoverned,
// as before.
#define TCPU_TurboMode        TeensyCPUTurbo_Enable
#define TCPU_TurboSpeed       TEENSY_CPU_TURBO_MAX
#define TCPU_TurboNoBadlines  false
// A request for speed from the 6510 must stand this long before the program moves to the emulator:
// a program that turns turbo off around each frame's raster work, or a C128 program that runs at
// 2 MHz in the border, asks again within a frame and never pays for the move.
#define TCPU_TakeoverDelayuS  25000

enum TCPUStates { TCPU_Off, TCPU_Waiting, TCPU_Running, TCPU_Native };

// Why the program goes back to the 6510
enum TCPUHandBacks { TCPU_HB_None, TCPU_HB_Slow, TCPU_HB_Raster, TCPU_HB_Cia, TCPU_HB_Nmi };
static const char tcpuHandBackWhy[][40] PROGMEM = {
   "", "1 MHz asked for", "a VIC interrupt set up ($D01A)", "a CIA1 interrupt other than timer A", "a CIA2 NMI set up ($DD0D)",
};

static uint8_t   tcpuState = TCPU_Off;
static Cpu6502   tcpuCpu;
static uint8_t  *tcpuProgram = NULL;  // what the menu launched, from $0801, until the first READY.
static uint16_t  tcpuProgramLen;
static uint8_t   tcpuCia[16];         // CIA1 as written
static uint8_t   tcpuIcr, tcpuIcrMask; // timer A's flag and mask bit, as the emulated KERNAL sees them
static uint32_t  tcpuIrqAtuS, tcpuFlushAtuS;
static bool      tcpuDid;             // a mailbox command was answered in this poll
static bool      tcpuHeld = false;    // the C64 is held: DMA_State is ours until it is let go
static bool      tcpuParked = false;  // its 6510 runs the park loop: each transfer holds it, then lets it go
static TeensyCPUTurboState tcpuTurbo;
static TeensyCPUPace tcpuPace;
static bool      tcpuScreenOn;        // $D011 bit 4 as last written, for the badline charge
static uint8_t   tcpuHandBack;        // TCPUHandBacks: set by a bus write, acted on at the next stop

// Read by the bus ISR: plain globals, in DTCM
static volatile bool tcpuNative;      // the program runs on the 6510: TDrive's IO1/IO2 answer it
static volatile bool tcpuStubOn;      // IO2 serves tcpuStub, the resume code
static uint8_t   tcpuStub[TEENSY_CPU_STUB_LEN];
static volatile uint16_t tcpuSnoopLog[16];   // the 6510's writes to $D030/$D031: register << 8 | value
static volatile uint8_t tcpuSnoopHead;
static uint8_t   tcpuSnoopTail;
static uint16_t  tcpuSnoopSkip;       // $D030 on a C128, where it is the machine's own 2 MHz switch
static bool      tcpuWant;            // the 6510 asked for speed at tcpuWantAtuS
static uint32_t  tcpuWantAtuS;

// The park routine (TeensyCPUHandoff.h): an NMI goes through the KERNAL's $FE43 (SEI, JMP ($0318))
// or the RAM vector to TCPU_ParkAt, which saves the 6510's registers on its stack, counts itself in
// at TCPU_ParkFlag and then reads only itself, so an immediate hold always stops it on a read. The
// VIC never sees $1000-$1FFF of banks 0 and 2, so the video flush never writes it. A later NMI
// (RESTORE, or CIA2's) comes back to the same loop and counts itself again, and each count is an
// NMI for the emulated 6502: read at each video flush, taken at the next stop on the run budget.
#define TCPU_ParkOn    1         // 0 to hold the C64 for the whole run, as before
#define TCPU_ParkAt    TEENSY_CPU_PARK_AT
#define TCPU_ParkFlag  TEENSY_CPU_PARK_COUNT
static const uint8_t tcpuNmiEntry[] = { 0x78, 0x6c, 0x18, 0x03 };
static uint8_t tcpuNmiCount, tcpuNmis;  // TCPU_ParkFlag as last read; its counts not yet taken

// RAM writes (the flush) and color RAM go out in runs: DMA costs a few cycles to start
static uint8_t   tcpuRun[256];
static uint16_t  tcpuRunAt, tcpuRunLen;

// Where a command's time goes, from TEENSY_CPU_LINE, where it starts, to READY. (TEENSY_CPU_MAIN):
// printed to USB serial when it took TCPU_ProfMinmS or more. Times are ARM cycles (ARM_DWT_CYCCNT).
#define TCPU_ProfMinmS  100
enum TCPUProfIn { TCPU_InSlice, TCPU_InRun, TCPU_InFlush };
static struct {
   bool On;
   uint8_t In;                         // TCPU_InSlice, TCPU_InRun or TCPU_InFlush
   uint32_t StartuS;
   uint64_t Cycles, Instructions;      // the 6502's, at the start
   uint64_t Slice, Run, Flush;         // in TCPU_Slice, in BasicEmuRun, in BasicEmuFlushVideo
   uint64_t Dma[3];                    // in DMA, by In
   uint32_t Reads, Writes, Batches, BatchBytes, Irqs, IrqsLate;
} tcpuProf;

// Where the 6502's cycles go, by PC: a sample at each stop on the run budget, every TCPU_RunCycles
// or so of them, so a PC's samples count the cycles of the code just before it. A stop a hook's
// cycles caused (none ran since) is left out: those are the hooks' time, timed above. Printed
// with the profile, for tools/basic-accel/pc-profile.mjs to name: the ROMs by 4 bytes, the rest
// by page. Not kept if there is no room for it.
#define TCPU_PcRoms     0x1000                   // $A000-$BFFF, then $E000-$FFFF, by 4 bytes
#define TCPU_PcBuckets  (TCPU_PcRoms + 0x100)
// The REU TeensyCPU.h answers at $DF00, for a Multi IO set with the REU in it: the REU handler's own
// memory (IOH_REU.c), set up by its InitHndlr_REU once the emulator's heap is taken (TCPU_Start), so
// the size, the pre-load image and an SD-backed REU larger than 512K are the menu's REU settings.
// Its memory and SD write-back are the REU handler's (PollingHndlr_REU). While the emulator runs,
// the registers are TeensyCPU.h's, since the program's RAM is the emulator's copy and its stores to
// $DF01 never reach the bus; while a program runs on the 6510 they are the REU handler's, beside
// TDrive KERNAL's snoop as in Multi IO (IO2Hndlr_SnoopREU), with its DMA to the real RAM. Each move
// carries them across (TCPU_ReuToHandler, TCPU_ReuFromHandler). The special button stays TeensyCPU's.
static bool tcpuReu = false;
void IO2Hndlr_SnoopREU(uint8_t Address, bool R_Wn);   // REUSnoopShare.c, included after this file
bool REUShareDisarm();

#ifdef Fab04_REU

// TeensyCPU.h's Prepare: an SD-backed REU's pages in, and marked written where the transfer writes
FLASHMEM static bool TCPU_ReuPrepare(uint32_t Start, uint32_t Len, bool FixReu, bool Writes)
{
   if (!REUSD_Dirty) return true;
   return REUSDCachePages(Start, Len, FixReu) && REUSDPagesCached(Start, Len, FixReu, Writes);
}

FLASHMEM static void TCPU_ReuStart()
{
   if (!(MultiIOMask & mioREU)) return;
   void (*Btn)(bool) = fSpecialBtnChange;
   bool (*Snoop)(uint16_t, bool) = PendingfBusSnoop;
   REUMaxBanks = IOS_RAMBanks(MultiIOCfg, MAX_REU_BANKS);   // as InitHndlr_MultiIO leaves it
   InitHndlr_REU();
   PendingfBusSnoop = Snoop;   // InitHndlr_REU clears the staged snoop, long since promoted by now; left as it was
   fSpecialBtnChange = Btn;
   if (!NumREU_Banks) return;
   TeensyCPUReu.Pages = REU_PageTbl;
   TeensyCPUReu.Size = REU_Size;
   TeensyCPUReu.Prepare = TCPU_ReuPrepare;
   tcpuReu = true;
   Serial.printf("TeensyCPU: REU of %luK at $DF00\n", REU_Size / 1024);
}

// The registers to the REU handler, as a program moves to the 6510; its status keeps the 1764 bit, and
// the bits a 1764 reads as 1 are set
FLASHMEM static void TCPU_ReuToHandler()
{
   if (!tcpuReu) return;
   memcpy(REURegs, TeensyCPUReu.Reg, REUReg_NumRegs);
   REURegs[REUReg_Status] = (uint8_t)((REURegs[REUReg_Status] & 0xe0) | (REU_Size > 0x20000 ? REUReg_Status_256kChips : 0));
   REURegs[REUReg_InterruptMask] |= 0x1f;
   REURegs[REUReg_AddressControl] |= 0x3f;
}

// And back, as the emulator takes the program: a $FF00 trigger the 6510 left armed is dropped, since
// the emulator runs such a command at once, and the REU's interrupt line let go, since only the
// jiffy IRQ reaches the emulated 6502
FLASHMEM static void TCPU_ReuFromHandler()
{
   if (!tcpuReu) return;
   if (REUShareDisarm()) Serial.println("TeensyCPU: an REU command waiting for $FF00 was dropped as the program moved here");
   SetIRQDeassert;
   memcpy(TeensyCPUReu.Reg, REURegs, REUReg_NumRegs);
   TeensyCPUReu.Reg[TCReuStatus] &= 0xe0;          // TeensyCPU.h adds the 1764 bit as it reads
   memcpy(TeensyCPUReu.Shadow, TeensyCPUReu.Reg, sizeof TeensyCPUReu.Shadow);
}

FLASHMEM static void TCPU_ReuStop()
{
   TeensyCPUReu.Size = 0;
   if (!tcpuReu) return;
   tcpuReu = false;
   if (TeensyCPUReu.Transfers) Serial.printf("TeensyCPU: REU did %lu transfers, %lu bytes\n", TeensyCPUReu.Transfers, TeensyCPUReu.Bytes);
   TeensyCPUReu.Transfers = TeensyCPUReu.Bytes = 0;
   FreeREU();
}
#else
static void TCPU_ReuStart() {}
static void TCPU_ReuStop() {}
static void TCPU_ReuToHandler() {}
static void TCPU_ReuFromHandler() {}
#endif

static uint32_t *tcpuPcHist = NULL;
static uint32_t  tcpuPcSamples, tcpuPcJitter;
static uint64_t  tcpuPcNextAt;         // the 6502's Cycles at the next sample: governed runs stop far more often

static inline unsigned TCPU_PcBucket(uint16_t Pc)
{
   if (Pc >= 0xa000 && Pc < 0xc000) return (Pc - 0xa000u) >> 2;
   if (Pc >= 0xe000) return 0x800 + ((Pc - 0xe000u) >> 2);
   return TCPU_PcRoms + (Pc >> 8);
}

static const char tcpuHookNames[BasicEmuHook_Count][10] PROGMEM = {
   "FADDT", "FSUBT", "FMULTT", "FDIVT", "FADD", "FSUB", "FMULT", "FDIV",
   "FIN", "QINT", "AYINT", "POLY1", "POLY2", "LOG", "SIN", "COS", "VarSearch", "AryScan", "UMULT", "MOVFM", "MOVMF", "PTRGET", "CHRGET",
};

FLASHMEM static void TCPU_Fail(const char *Why)
{
   Serial.printf("TeensyCPU: %s (PC $%04x), back to the menu\n", Why, tcpuCpu.PC);
   tcpuState = TCPU_Off;
   TCPULive = false;
   BtnPressed = true;
}

// While a slice runs, isrPHI2 is masked at its pin (FTPhi2). Between transfers it has nothing to
// do, yet its waits for RWn and the PLA alone are nS_RWnReady + nS_PLAprop of every ~1 uS cycle,
// taken from the 6502 and the hooks alike. It is
// unmasked for each transfer and between slices, so the main loop, the drive and the way back to
// the menu see it as ever.
#define TCPU_MaskPhi2  1   // 0 to leave isrPHI2 running, to tell the masking's effects from the rest

FLASHMEM static void TCPU_Phi2(bool On)
{
   if (TCPU_MaskPhi2) FTPhi2(On);
}

FLASHMEM static bool TCPU_Dma(DMA_Trans_RnW RnW, uint16_t Addr, uint8_t *Buf, uint32_t Len)
{
   uint32_t Began = ARM_DWT_CYCCNT;
   const bool Masked = FTPhi2Off;
   TCPU_Phi2(true);
   bool Ok;
   SetUpDMA(RnW, Addr, Buf, Len, DMA_ADDR_INCREMENT);
   if (tcpuParked)
   {
      DMA_State = DMA_S_StartDriven;
      Ok = WaitForDMAState(DMA_S_DisableReady, DMATransferCeilingmS(Len));
   }
   else
   {
      DMA_State = DMA_S_TransferReady;
      Ok = FinishDMA();
   }
   if (Masked) TCPU_Phi2(false);
   uint32_t Took = ARM_DWT_CYCCNT - Began;
   tcpuProf.Dma[tcpuProf.In] += Took;
   if (RnW == DMA_READ) tcpuProf.Reads++;
   else if (Len == 1) tcpuProf.Writes++;
   else
   {
      tcpuProf.Batches++;
      tcpuProf.BatchBytes += Len;
   }
   if (Ok) return true;
   TCPU_Fail(RnW == DMA_READ ? "a DMA read failed" : "a DMA write failed");
   return false;
}

FLASHMEM static void TCPU_RunOut()
{
   if (!tcpuRunLen) return;
   if (tcpuState == TCPU_Running) TCPU_Dma(DMA_WRITE, tcpuRunAt, tcpuRun, tcpuRunLen);
   tcpuRunLen = 0;
}

FLASHMEM static uint32_t TCPU_TimerAuS()
{
   uint32_t Latch = tcpuCia[4] | tcpuCia[5] << 8;
   uint32_t Hz = MeasuredVidStd == rvtcNTSC ? NTSCBusFreq : PALBusFreq;
   return (uint32_t)(((uint64_t)Latch + 1) * 1000000u / Hz);
}

FLASHMEM static void TCPU_IrqUpdate()
{
   if (tcpuCia[0xe] & 1)
   {
      uint32_t Now = micros();
      if ((int32_t)(Now - tcpuIrqAtuS) >= 0)
      {
         tcpuIcr |= 1;
         tcpuProf.Irqs++;
         uint32_t Period = TCPU_TimerAuS();
         tcpuIrqAtuS += Period;
         if ((int32_t)(Now - tcpuIrqAtuS) >= 0)  // a slice ran long: no burst of IRQs to catch up
         {
            tcpuIrqAtuS = Now + Period;
            tcpuProf.IrqsLate++;
         }
      }
   }
   TCPUIrq = tcpuIcr & tcpuIcrMask & 1;
}

FLASHMEM uint8_t TCPU_BusRead(uint16_t Addr)
{
   uint8_t Value;
   if (TeensyCPURead(Addr, &Value)) return Value;
   if (TeensyCPUTurboRead(&tcpuTurbo, Addr, &Value)) return Value;
   TCPU_RunOut();
   if (tcpuState != TCPU_Running || !TCPU_Dma(DMA_READ, Addr, &Value, 1)) return 0xff;
   if ((Addr & 0xff0f) == 0xdc0d)
   {
      Value = (uint8_t)((Value & 0x7e) | (tcpuIcr & 1) | (TCPUIrq ? 0x80 : 0));
      tcpuIcr = 0;
      TCPUIrq = false;
   }
   return Value;
}

FLASHMEM void TCPU_BusWrite(uint16_t Addr, uint8_t Value)
{
   int Ours = TeensyCPUWrite(Addr, Value);
   if (Ours)
   {
      if (Ours == 2) tcpuDid = true;
      return;
   }
   if (tcpuState != TCPU_Running) return;
   if (TeensyCPUTurboWrite(&tcpuTurbo, Addr, Value))
   {
      if (tcpuTurbo.Speed == 0) tcpuHandBack = TCPU_HB_Slow;   // 1 MHz is the 6510's own
      return;
   }
   if (Addr == 0xd011 && (bool)(Value & 0x10) != tcpuScreenOn)
   {
      tcpuScreenOn = Value & 0x10;
      tcpuTurbo.Changed = true;
   }
   if (Addr < 0xd000 || Addr >= 0xe000 || (Addr >= 0xd800 && Addr < 0xdc00))
   {
      if (tcpuRunLen && (tcpuRunAt + tcpuRunLen != Addr || tcpuRunLen == sizeof tcpuRun)) TCPU_RunOut();
      if (!tcpuRunLen) tcpuRunAt = Addr;
      tcpuRun[tcpuRunLen++] = Value;
      return;
   }
   TCPU_RunOut();
   TCPU_Dma(DMA_WRITE, Addr, &Value, 1);
   // Interrupts the real chips raise reach only the 6510: the write has gone to the chip, and the
   // program follows it to the 6510, where the interrupt it set up will be taken.
   if (Addr == 0xd01a && (Value & 0x0f)) tcpuHandBack = TCPU_HB_Raster;
   else if (Addr == 0xdd0d && (Value & 0x9f) > 0x80) tcpuHandBack = TCPU_HB_Nmi;
   if ((Addr & 0xff00) != 0xdc00) return;
   uint8_t R = Addr & 0x0f;
   if (R == 0xd)
   {
      if ((Value & 0x9e) > 0x80) tcpuHandBack = TCPU_HB_Cia;   // timer B, TOD alarm, serial or FLAG
      if (Value & 0x80) tcpuIcrMask |= Value & 0x1f;
      else tcpuIcrMask &= (uint8_t)~(Value & 0x1f);
   }
   else tcpuCia[R] = Value;
   if ((R == 0xe && (Value & 0x11)) || (R == 0x5 && !(tcpuCia[0xe] & 1))) tcpuIrqAtuS = micros() + TCPU_TimerAuS();
   TCPUIrq = tcpuIcr & tcpuIcrMask & 1;
}

FLASHMEM bool TeensyCPU_Running() { return TCPULive && tcpuState == TCPU_Running; }

// While the program runs on the 6510 its LOAD and SAVE reach TDrive as under the TDrive handler.
// While the emulator runs, the parked 6510 never reaches IO1 or IO2, and before that, in the launch,
// its cold start must find no drive there.
FASTRUN void IO1Hndlr_TeensyCPU(uint8_t Address, bool R_Wn)
{
   if (tcpuNative) IO1Hndlr_TDrive(Address, R_Wn);
}

FASTRUN void IO2Hndlr_TeensyCPU(uint8_t Address, bool R_Wn)
{
   if (tcpuStubOn)
   {
      const uint8_t At = (uint8_t)(Address - (TEENSY_CPU_STUB_AT & 0xff));
      if (At < TEENSY_CPU_STUB_LEN)
      {
         if (R_Wn) DataPortWriteWaitLog(tcpuStub[At]);
         return;
      }
   }
   if (!tcpuNative) return;
#ifdef Fab04_REU
   if (tcpuReu && Address < REUReg_NumRegs)   // the REU's own registers, as Multi IO answers them beside TDrive KERNAL
   {
      IO2Hndlr_SnoopREU(Address, R_Wn);
      return;
   }
#endif
   IO2Hndlr_TDrive(Address, R_Wn);
}

// fBusSnoopLate while the program runs on the 6510: its writes to $D030/$D031, for the polling
// handler. One test on a write cycle, nothing on a read; a match waits for the data, as an IO1
// write handler does.
FASTRUN void TCPU_Snoop(uint16_t Address, bool R_Wn)
{
   if (R_Wn || (Address & 0xfffe) != 0xd030 || Address == tcpuSnoopSkip) return;
   const uint8_t Head = tcpuSnoopHead;
   tcpuSnoopLog[Head & 15] = (uint16_t)((Address & 1) << 8 | DataPortWaitRead());
   tcpuSnoopHead = (uint8_t)(Head + 1);
}

// Masked while it reads and sets fBusSnoopLate, which another owner may hold: false if one does
MASKEDRUN static bool TCPU_SnoopSet(bool On)
{
   __disable_irq();
   const bool Ours = fBusSnoopLate == NULL || fBusSnoopLate == &TCPU_Snoop;
   if (Ours) fBusSnoopLate = On ? &TCPU_Snoop : NULL;
   __enable_irq();
   return Ours;
}

FLASHMEM static void TCPU_SnoopOn()
{
   tcpuSnoopSkip = (TimingVidTODClks & rvtcC128) ? 0xd030 : 0;
   tcpuSnoopTail = tcpuSnoopHead;
   if (!TCPU_SnoopSet(true)) Serial.println("TeensyCPU: the bus's late snoop is taken; $D030/$D031 are not watched");
}

FLASHMEM static void TCPU_SnoopOff() { TCPU_SnoopSet(false); }

// The remote protocol's memory commands, while the emulated 6502 runs BASIC: the C64's RAM is the
// emulator's copy, which flushes what is written here to the C64 and would overwrite what DMA put
// there. RAM and ROM read as the emulated port maps them, and I/O, where it maps it in, is the C64's
// chips. False when the mode is not running, for the caller's own DMA; else *Ok says how it went.
FLASHMEM bool TeensyCPU_RemoteMem(bool Write, uint16_t Addr, uint8_t *Buf, uint32_t Len, bool *Ok)
{
   if (!TeensyCPU_Running()) return false;
   *Ok = true;
   for (uint32_t i = 0; i < Len && *Ok; i++)
   {
      uint16_t At = (uint16_t)(Addr + i);
      if (!BasicEmu.ReadMap[At >> 8])   // I/O
      {
         TCPU_RunOut();
         *Ok = TCPU_Dma(Write ? DMA_WRITE : DMA_READ, At, &Buf[i], 1);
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

FLASHMEM __attribute__((noinline)) void TeensyCPU_Stop()  // noinline: BasicEmu.h, BasicEmuHeapP
{
   TCPU_Phi2(true);
   TCPU_SnoopOff();
   tcpuNative = tcpuStubOn = false;
   tcpuHandBack = TCPU_HB_None;
   tcpuWant = false;
   TCPULive = false;
   tcpuState = TCPU_Off;
   tcpuRunLen = 0;
   TCPU_ReuStop();
   free(BasicEmuHeap);
   BasicEmuHeap = NULL;
   free(tcpuPcHist);
   tcpuPcHist = NULL;
   free(tcpuProgram);
   tcpuProgram = NULL;
   if (tcpuHeld) DMA_State = DMA_S_DisableReady;   // SetUpMainMenuROM dropped /DMA itself
   tcpuHeld = tcpuParked = false;
   tcpuProf.On = false;               // a command the way out cut short: its profile is not the next run's
}

FLASHMEM void InitHndlr_TeensyCPU()
{
   if (tdProbing)                   // as InitHndlr_TDrive: a probe the menu did not finish
   {
      tdProbing = false;
      TD_LoadDevices();
      vio_arm_scan(vio);
      vio_publish_devices(vio);
   }
   TD_AltButtonInit();
   // TDrive's KERNAL, which the 6502 runs here and the 6510 when a program goes back to it: Multi IO's set, which holds both
   IOS_DescFill(IOSDesc, (MultiIOMask & mioTeensyCPU) ? (IOSMask)MultiIOMask : (IOSMask)iosTDriveKernal, MultiIOCfg);
   tdDrivePoll = &PollingHndlr_TeensyCPU;
   TeensyCPU_Stop();                // nothing held: a launch starts from the TR menu
   tcpuState = TCPU_Waiting;          // the C64 is still in the launch handshake
}

// The park routine and both NMI vectors to it, the C64 held
FLASHMEM static bool TCPU_ParkWrite()
{
   uint8_t Code[TEENSY_CPU_PARK_LEN], Vector[2] = { TCPU_ParkAt & 0xff, TCPU_ParkAt >> 8 };
   memcpy(Code, TeensyCPUParkCode, sizeof Code);   // from flash: the bus ISR reads a DMA's buffer
   return TCPU_Dma(DMA_WRITE, TCPU_ParkAt, Code, sizeof Code) && TCPU_Dma(DMA_WRITE, 0x0318, Vector, 2) &&
          TCPU_Dma(DMA_WRITE, 0xfffa, Vector, 2);   // RAM's own vector, for a KERNAL banked out
}

// An NMI on the 6510, which must not be held; true once *Count (TCPU_ParkFlag) is not 0 or the
// time is up, false if a DMA failed
FLASHMEM static bool TCPU_Nmi(uint16_t CountAt, uint8_t *Count)
{
   const uint8_t Was = *Count;
   SetNMIAssert;                     // on the running CPU: an edge seen while held may be lost
   delayMicroseconds(20);
   SetNMIDeassert;
   // The 6510 takes the NMI within an instruction, and the code it reaches writes; until it is
   // done, an immediate hold could land on a write, so the first look waits well past that.
   delayMicroseconds(200);
   for (uint32_t Began = millis(); *Count == Was && millis() - Began < 100; delayMicroseconds(500))
      if (!TCPU_Dma(DMA_READ, CountAt, Count, 1)) return false;
   return true;
}

// The held C64 let go and parked: *Flag is the park routine's count, 0 if it never got there
FLASHMEM static bool TCPU_ParkEnter(uint8_t *Flag)
{
   if (!CloseDMA())
   {
      TCPU_Fail("could not let the C64 go");
      return false;
   }
   tcpuHeld = false;
   tcpuParked = true;
   *Flag = 0;
   return TCPU_Nmi(TCPU_ParkFlag, Flag);
}

// The parked 6510's $01: TEENSY_CPU_PARK_IO while the 6502's I/O goes to the bus, PARK_RAM while
// DMA must reach the RAM under I/O. The park loop stores it within a pass; no DMA meanwhile.
FLASHMEM static bool TCPU_ParkPort(uint8_t Bits)
{
   if (!TCPU_Dma(DMA_WRITE, TEENSY_CPU_PARK_PORT, &Bits, 1)) return false;
   delayMicroseconds(50);
   return true;
}

// The held C64's 6510 into the park loop, and the C64 let go. Left held, as before the park
// loop, if the KERNAL does not take an NMI the stock way or the loop never counts itself in.
FLASHMEM static bool TCPU_Park()
{
   if (!TCPU_ParkOn) return true;
   if (KernalBin[0x1ffa] != (0xfe43 & 0xff) || KernalBin[0x1ffb] != 0xfe43 >> 8 ||
       memcmp(KernalBin + 0x1e43, tcpuNmiEntry, sizeof tcpuNmiEntry))
   {
      Serial.println("TeensyCPU: the KERNAL's NMI entry is not the stock one; the C64 stays held");
      return true;
   }
   uint8_t Flag = 0;
   if (!TCPU_ParkWrite() || !TCPU_ParkEnter(&Flag)) return false;
   tcpuNmiCount = Flag;
   tcpuNmis = 0;
   if (Flag) return true;
   tcpuParked = false;
   Serial.println("TeensyCPU: the C64 did not reach the park loop; holding it");
   if (HoldC64())
   {
      tcpuHeld = true;
      return true;
   }
   TCPU_Fail("could not hold the C64");
   return false;
}

// The program as the C64's RAM holds it, against the file the menu streamed to it (XferImage), which
// stays in the Teensy's RAM: menu launches came out corrupted. A few bytes apart, the file's copy
// is used and the changes go to Serial; many, and the buffer has more likely been reused since.
#define TCPU_CheckMaxFix  64
FLASHMEM static void TCPU_CheckProgram()
{
   if (!XferImage || XferSize != tcpuProgramLen + 2u || XferImage[0] != 0x01 || XferImage[1] != 0x08)
   {
      Serial.println("TeensyCPU: no copy of the launched file to check the program against");
      return;
   }
   const uint8_t *File = XferImage + 2;
   uint32_t Changed = 0;
   for (uint32_t i = 0; i < tcpuProgramLen; i++)
   {
      if (tcpuProgram[i] == File[i]) continue;
      if (Changed++ < 16) Serial.printf("  $%04lx: file $%02x, C64 $%02x\n", 0x801 + i, File[i], tcpuProgram[i]);
   }
   if (!Changed) Serial.println("TeensyCPU: the program matches the launched file");
   else if (Changed <= TCPU_CheckMaxFix)
   {
      Serial.printf("TeensyCPU: %lu of %u program bytes differ from the launched file; using the file's\n", Changed, tcpuProgramLen);
      memcpy(tcpuProgram, File, tcpuProgramLen);
   }
   else Serial.printf("TeensyCPU: %lu of %u program bytes differ from the launched file; keeping the C64's\n", Changed, tcpuProgramLen);
}

// The C64 held: its BASIC ROM and the program the menu loaded, then the emulator from reset
FLASHMEM static __attribute__((noinline)) void TCPU_Start()  // noinline: BasicEmu.h, BasicEmuHeapP
{
   if (vio == NULL || !vioReady || !KernalLoaded)
   {
      Serial.println("TeensyCPU: no TDrive KERNAL to run (see the lines above), the C64 runs on");
      tcpuState = TCPU_Off;
      return;
   }
   BasicEmuHeap = (BasicEmuState *)malloc(sizeof(BasicEmuState));
   uint8_t *Basic = (uint8_t *)malloc(0x3000);  // and the character ROM after it
   if (!BasicEmuHeap || !Basic)
   {
      free(Basic);
      TCPU_Fail("out of memory");
      return;
   }
   if (!HoldC64())
   {
      free(Basic);
      TCPU_Fail("could not hold the C64");
      return;
   }
   tcpuHeld = true;
   tcpuState = TCPU_Running;          // TCPU_Dma's reads are live from here
   uint8_t Zp[4];                   // TXTTAB, VARTAB
   uint8_t *Chargen = NULL;
   bool Ok = TCPU_Dma(DMA_READ, 0xa000, Basic, 0x2000) && TCPU_Dma(DMA_READ, 0x2b, Zp, sizeof Zp);
   if (Ok)
   {
      uint16_t Start = Zp[0] | Zp[1] << 8, End = Zp[2] | Zp[3] << 8;
      Chargen = End <= TCPU_CharCopy ? Basic + 0x2000 : NULL;   // a program over the copy leaves the emulator's blank
      Ok = !Chargen || TCPU_Dma(DMA_READ, TCPU_CharCopy, Chargen, 0x1000);
      if (Ok && Start == 0x801 && End > 0x803 && End <= 0xa000)
      {
         tcpuProgramLen = End - 0x801;
         tcpuProgram = (uint8_t *)malloc(tcpuProgramLen);
         Ok = tcpuProgram && TCPU_Dma(DMA_READ, 0x801, tcpuProgram, tcpuProgramLen);
         if (Ok) TCPU_CheckProgram();
      }
   }
   if (!Ok)
   {
      free(Basic);
      if (tcpuState == TCPU_Running) TCPU_Fail("could not read the program");
      return;
   }
   if (!Chargen) Serial.println("TeensyCPU: the program covers the character ROM's copy; the emulator's is blank");
   BasicEmuInit(NULL, Basic, KernalBin, Chargen, (1u << BasicEmuHook_Count) - 1);
   free(Basic);
   tcpuPcHist = (uint32_t *)malloc(TCPU_PcBuckets * sizeof *tcpuPcHist);
   if (!TeensyCPUSetPal(BasicEmu.Kernal, MeasuredVidStd != rvtcNTSC))
      Serial.println("TeensyCPU: the KERNAL's PAL test is not the stock one; left as it is");
#ifdef Fab04_TDriveDMALoad
   vio_set_dma(vio, TeensyCPUDmaWrite, TeensyCPUDmaRead, NULL, tdDmaBuf, sizeof tdDmaBuf);
#endif
   TeensyCPU.V = vio;
   TeensyCPU.Commands = 0;
   memcpy(TeensyCPU.Desc, IOSDesc, sizeof TeensyCPU.Desc);   // as InitHndlr_TeensyCPU filled it
   TCPU_ReuStart();   // after the heap and the program's copy: its banks start in RAM_Image, then take what RAM2 has left
   memset(tcpuCia, 0, sizeof tcpuCia);
   tcpuIcr = tcpuIcrMask = 0;
   tcpuFlushAtuS = micros();
   tcpuScreenOn = false;
   TeensyCPUTurboReset(&tcpuTurbo, TCPU_TurboMode, TCPU_TurboSpeed, TCPU_TurboNoBadlines);
   TeensyCPUReset(&tcpuCpu);
   TeensyCPUTrapLine();
   if (!TCPU_Park()) return;
   TCPULive = true;
   Serial.printf("TeensyCPU: running, %u bytes of program, the C64 %s\n", tcpuProgram ? tcpuProgramLen : 0,
                 tcpuParked ? "parked" : "held");
}

static void TCPU_ProfEnd();

// The parked 6510 back to the program at R: the RAM DMA can reach and the registers. Full writes
// every byte of the emulator's RAM, the RAM under I/O first while the park loop has $01 at $34;
// otherwise only what the park changed (Saved: the park routine's bytes, then $0318 and $FFFA's
// two each). Then an NMI brings the 6510 to the resume code in IO2, where it spins on reads only
// while the park routine, the vectors and the stack page get their bytes back, and goes. False,
// with the 6510 still parked, if R leaves no room for the RTI frame on the stack page.
FLASHMEM static bool TCPU_Resume(const TeensyCPURegs *R, bool Full, const uint8_t *Saved)
{
   uint8_t Frame[3], Tail[TEENSY_CPU_TAIL_LEN];
   uint16_t FrameAt, TailAt;
   if (!TeensyCPUResumeCode(R, tcpuStub, Frame, &FrameAt, Tail, &TailAt))
   {
      Serial.printf("TeensyCPU: S=$%02x leaves no room to resume the 6510; the program stays here\n", R->S);
      return false;
   }
   TCPU_RunOut();
   if (Full && (!TCPU_ParkPort(TEENSY_CPU_PARK_RAM) || !TCPU_Dma(DMA_WRITE, 0xd000, &BasicEmu.Ram[0xd000], 0x1000) ||
                !TCPU_ParkPort(TEENSY_CPU_PARK_IO)))
      return false;
   uint8_t Vector[2] = { TEENSY_CPU_STUB_AT & 0xff, TEENSY_CPU_STUB_AT >> 8 }, Count = 0;
   if (!TCPU_Dma(DMA_READ, TEENSY_CPU_STUB_COUNT, &Count, 1) || !TCPU_Dma(DMA_WRITE, 0x0318, Vector, 2) ||
       !TCPU_Dma(DMA_WRITE, 0xfffa, Vector, 2))
      return false;
   tcpuStubOn = true;
   const uint8_t Was = Count;
   if (!TCPU_Nmi(TEENSY_CPU_STUB_COUNT, &Count)) return false;
   if (Count == Was)
   {
      tcpuStubOn = false;
      TCPU_Fail("the 6510 did not leave the park loop");
      return false;
   }
   if (Full)
   {
      BasicEmuMarkAllDirty();
      BasicEmuFlushAll();
      TCPU_RunOut();
   }
   else if (!TCPU_Dma(DMA_WRITE, TCPU_ParkAt, (uint8_t *)Saved, TEENSY_CPU_PARK_LEN) ||
            !TCPU_Dma(DMA_WRITE, 0x0318, (uint8_t *)Saved + TEENSY_CPU_PARK_LEN, 2) ||
            !TCPU_Dma(DMA_WRITE, 0xfffa, (uint8_t *)Saved + TEENSY_CPU_PARK_LEN + 2, 2))
      return false;
   if (!TCPU_Dma(DMA_WRITE, FrameAt, Frame, sizeof Frame) || !TCPU_Dma(DMA_WRITE, TailAt, Tail, sizeof Tail)) return false;
   tcpuStub[TEENSY_CPU_STUB_SPIN] = TEENSY_CPU_STUB_GO;
   delayMicroseconds(100);   // the 6510 leaves the IO2 page within a few instructions
   tcpuStubOn = false;
   tcpuParked = false;
   return true;
}

// From the emulator to the 6510, at a stop between two of the 6502's instructions
FLASHMEM static void TCPU_HandBack()
{
   const uint8_t Why = tcpuHandBack;
   tcpuHandBack = TCPU_HB_None;
   if (!tcpuParked)
   {
      Serial.printf("TeensyCPU: %s, but the C64 is held, not parked; the program stays here\n", tcpuHandBackWhy[Why]);
      return;
   }
   TeensyCPURegs R = { tcpuCpu.PC, tcpuCpu.A, tcpuCpu.X, tcpuCpu.Y, tcpuCpu.S, tcpuCpu.P, BasicEmu.Ddr, BasicEmu.Port };
   TCPU_ProfEnd();
   if (!TCPU_Resume(&R, true, NULL)) return;
   TCPULive = false;
   tcpuState = TCPU_Native;
   TCPU_ReuToHandler();
   tcpuNative = true;
   tcpuWant = false;
   TCPU_SnoopOn();
   Serial.printf("TeensyCPU: %s; the program runs on the 6510 from $%04x\n", tcpuHandBackWhy[Why], R.PC);
}

// CIA1 timer A's latch as the KERNAL sets it: the 6510 may have set another, which no read shows
#define TCPU_JiffyLatchPAL   0x4025
#define TCPU_JiffyLatchNTSC  0x4295

// From the 6510 to the emulator: park it, read its registers and its RAM, and go on from there
FLASHMEM static __attribute__((noinline)) void TCPU_TakeOver()
{
   if (!HoldC64())
   {
      Serial.println("TeensyCPU: could not hold the C64; the program stays on the 6510");
      return;
   }
   tcpuHeld = true;
   uint8_t Saved[TEENSY_CPU_PARK_LEN + 4];   // what the park routine and its two vectors cover
   if (!TCPU_Dma(DMA_READ, TCPU_ParkAt, Saved, TEENSY_CPU_PARK_LEN) ||
       !TCPU_Dma(DMA_READ, 0x0318, Saved + TEENSY_CPU_PARK_LEN, 2) ||
       !TCPU_Dma(DMA_READ, 0xfffa, Saved + TEENSY_CPU_PARK_LEN + 2, 2))   // the KERNAL's, where it is in
      return;
   tcpuNative = false;            // TDrive's IO1/IO2 and the REU's go quiet: the 6510 stops in the park loop
   TCPU_SnoopOff();
   TCPU_ReuFromHandler();
   uint8_t Flag = 0;
   if (!TCPU_ParkWrite() || !TCPU_ParkEnter(&Flag)) return;
   uint8_t S = 0, Stack[8], Irq = 0;
   if (!Flag || !TCPU_Dma(DMA_READ, TEENSY_CPU_PARK_S, &S, 1)) return TCPU_Fail("the 6510 did not reach the park loop");
   for (int i = 0; i < 8; i++)
      if (!TCPU_Dma(DMA_READ, (uint16_t)(0x100 + (uint8_t)(S + 1 + i)), &Stack[i], 1)) return;
   TeensyCPURegs R;
   TeensyCPUParkRegs(S, Stack, &R);
   if (!TCPU_Dma(DMA_READ, 0xd01a, &Irq, 1)) return;
   if (Irq & 0x0f)   // its own raster or sprite interrupts: no use to it here
   {
      Serial.println("TeensyCPU: speed asked for with VIC interrupts on ($D01A); the program stays on the 6510");
      if (TCPU_Resume(&R, false, Saved))
      {
         tcpuNative = true;
         TCPU_SnoopOn();
      }
      return;
   }
   if (!TCPU_ParkPort(TEENSY_CPU_PARK_RAM) || !TCPU_Dma(DMA_READ, 2, &BasicEmu.Ram[2], 0x10000 - 2) ||
       !TCPU_ParkPort(TEENSY_CPU_PARK_IO))
      return;
   memcpy(&BasicEmu.Ram[TCPU_ParkAt], Saved, TEENSY_CPU_PARK_LEN);
   memcpy(&BasicEmu.Ram[0x0318], Saved + TEENSY_CPU_PARK_LEN, 2);
   memcpy(&BasicEmu.Ram[0xfffa], Saved + TEENSY_CPU_PARK_LEN + 2, 2);
   uint8_t *Io = BasicEmu.IoLast, Cra = 0;
   if (!TCPU_Dma(DMA_READ, 0xd011, &Io[0x011], 1) || !TCPU_Dma(DMA_READ, 0xd015, &Io[0x015], 1) ||
       !TCPU_Dma(DMA_READ, 0xd018, &Io[0x018], 1) || !TCPU_Dma(DMA_READ, 0xdd00, &Io[0xd00], 1) ||
       !TCPU_Dma(DMA_READ, 0xdc0e, &Cra, 1))
      return;
   Io[0x01a] = Irq;
   BasicEmu.Ddr = R.Ddr;
   BasicEmu.Port = R.Port;
   BasicEmuRemap();
   memset(BasicEmu.Dirty, 0, sizeof BasicEmu.Dirty);
   memset(BasicEmu.Dirty01, 0, sizeof BasicEmu.Dirty01);
#ifdef CPU6502_RUN_CACHE
   Cpu6502CacheReset(&BasicEmu.Cache);
   memset(BasicEmu.VarSlot, 0, sizeof BasicEmu.VarSlot);
#endif
   memset(&BasicEmu.FinMemo, 0, sizeof BasicEmu.FinMemo);
   tcpuCpu.PC = R.PC;
   tcpuCpu.A = R.A;
   tcpuCpu.X = R.X;
   tcpuCpu.Y = R.Y;
   tcpuCpu.S = R.S;
   tcpuCpu.P = R.P;
   const uint16_t Latch = MeasuredVidStd == rvtcNTSC ? TCPU_JiffyLatchNTSC : TCPU_JiffyLatchPAL;
   tcpuCia[4] = (uint8_t)Latch;
   tcpuCia[5] = (uint8_t)(Latch >> 8);
   tcpuCia[0xe] = Cra;
   tcpuIcr = 0;
   tcpuIcrMask = 1;
   tcpuIrqAtuS = micros() + TCPU_TimerAuS();
   TCPUIrq = false;
   tcpuNmiCount = Flag;
   tcpuNmis = 0;
   tcpuScreenOn = Io[0x011] & 0x10;
   tcpuTurbo.Changed = true;
   tcpuHandBack = TCPU_HB_None;
   tcpuState = TCPU_Running;
   TCPULive = true;
   Serial.printf("TeensyCPU: speed asked for; the program runs here from $%04x\n", R.PC);
}

FLASHMEM static void TCPU_ProfBegin()
{
   memset(&tcpuProf, 0, sizeof tcpuProf);
   memset(BasicEmu.HookCalls, 0, sizeof BasicEmu.HookCalls);
   memset(BasicEmu.HookNative, 0, sizeof BasicEmu.HookNative);
   memset(BasicEmu.HookTicksBy, 0, sizeof BasicEmu.HookTicksBy);
   BasicEmu.HookTicks = 0;
   BasicEmu.FinMemo.Hits = 0;
   BasicEmu.VarHits = 0;
   if (tcpuPcHist) memset(tcpuPcHist, 0, TCPU_PcBuckets * sizeof *tcpuPcHist);
   tcpuPcSamples = 0;
   tcpuProf.On = true;
   tcpuProf.StartuS = micros();
   tcpuProf.Cycles = tcpuCpu.Cycles;
   tcpuProf.Instructions = tcpuCpu.Instructions;
}

static FLASHMEM uint32_t TCPU_ProfuS(uint64_t ArmCycles) { return (uint32_t)(ArmCycles / (F_CPU_ACTUAL / 1000000)); }

static FLASHMEM void TCPU_ProfLine(const char *What, uint32_t uS, uint32_t WalluS)
{
   Serial.printf(PSTR("  %-34s %6lu.%01lu ms %3lu%%\n"), What, uS / 1000, uS / 100 % 10, (uint32_t)((uint64_t)uS * 100 / WalluS));
}

FLASHMEM static void TCPU_ProfEnd()
{
   if (!tcpuProf.On) return;
   tcpuProf.On = false;
   uint32_t WalluS = micros() - tcpuProf.StartuS;
   if (WalluS < TCPU_ProfMinmS * 1000) return;
   uint64_t Cycles = tcpuCpu.Cycles - tcpuProf.Cycles;
   uint32_t C64Hz = MeasuredVidStd == rvtcNTSC ? 1022727 : 985248;
   uint32_t Speed10 = (uint32_t)(Cycles * 10000000 / C64Hz / WalluS);
   uint32_t SliceuS = TCPU_ProfuS(tcpuProf.Slice), RunuS = TCPU_ProfuS(tcpuProf.Run);
   uint32_t HookuS = TCPU_ProfuS(BasicEmu.HookTicks), DmaRunuS = TCPU_ProfuS(tcpuProf.Dma[TCPU_InRun]);
   const bool Masked = FTPhi2Off;
   struct FTBench Irq;
   TCPU_Phi2(true);
   FTBenchIrq(&Irq);
   if (Masked) TCPU_Phi2(false);
   uint32_t FlushuS = TCPU_ProfuS(tcpuProf.Flush), DmaSliceuS = TCPU_ProfuS(tcpuProf.Dma[TCPU_InSlice]);
   // in millions: a half-hour run passes 2^32 of both
   Serial.printf(PSTR("TeensyCPU profile: %lu ms, %lu million 6502 cycles, %lu million instructions: %lu.%01lux a C64\n"),
                 WalluS / 1000, (uint32_t)(Cycles / 1000000), (uint32_t)((tcpuCpu.Instructions - tcpuProf.Instructions) / 1000000),
                 Speed10 / 10, Speed10 % 10);
   if (tcpuTurbo.Speed >= TEENSY_CPU_TURBO_MAX) Serial.println(PSTR("  speed: maximum"));
   else Serial.printf(PSTR("  speed: %ux a C64, badline timing %s\n"), TeensyCPUTurboMultiple[tcpuTurbo.Speed],
                      tcpuTurbo.NoBadlines ? "off" : "on");
   TCPU_ProfLine(PSTR("the main loop, outside the emulator"), WalluS > SliceuS ? WalluS - SliceuS : 0, WalluS);
   TCPU_ProfLine(PSTR("6502 emulation"), RunuS - HookuS - DmaRunuS, WalluS);
   TCPU_ProfLine(PSTR("hooks"), HookuS, WalluS);
   TCPU_ProfLine(PSTR("DMA from the 6502's I/O"), DmaRunuS, WalluS);
   TCPU_ProfLine(PSTR("video flush, its DMA included"), FlushuS, WalluS);
   TCPU_ProfLine(PSTR("DMA of writes left at a slice's end"), DmaSliceuS, WalluS);
   TCPU_ProfLine(PSTR("the slice's own (IRQ timer, clock)"), SliceuS - RunuS - FlushuS - DmaSliceuS, WalluS);
   Serial.printf(PSTR("  isrPHI2 and the rest, unmasked with the C64 held: %u.%02u%% of the CPU, %u ns an entry\n"),
                 Irq.IrqPercent, Irq.IrqHundredths, Irq.IrqNs);
   Serial.printf(PSTR("  DMA: %lu reads, %lu writes, %lu batches of %lu bytes; IRQs %lu, %lu of them late\n"),
                 tcpuProf.Reads, tcpuProf.Writes, tcpuProf.Batches, tcpuProf.BatchBytes, tcpuProf.Irqs, tcpuProf.IrqsLate);
   const uint32_t Holds = tcpuProf.Reads + tcpuProf.Writes + tcpuProf.Batches;
   if (tcpuParked) Serial.printf(PSTR("  the C64 parked: %lu holds, %lu a second\n"), Holds, (uint32_t)((uint64_t)Holds * 1000000 / WalluS));
   for (int i = 0; i < BasicEmuHook_Count; i++)
   {
      uint32_t Calls = BasicEmu.HookCalls[i];
      if (!Calls) continue;
      uint32_t uS = TCPU_ProfuS(BasicEmu.HookTicksBy[i]);
      uint32_t Ns = (uint32_t)(BasicEmu.HookTicksBy[i] * 1000 / (F_CPU_ACTUAL / 1000000) / Calls);
      Serial.printf(PSTR("  hook %-9s %7lu calls %6lu declined %6lu.%01lu ms %6lu ns a call\n"),
                    tcpuHookNames[i], Calls, BasicEmu.HookNative[i], uS / 1000, uS / 100 % 10, Ns);
   }
   if (BasicEmu.HookCalls[BasicEmuHook_Fin])
      Serial.printf(PSTR("  FIN remembered: %lu of %lu calls\n"), BasicEmu.FinMemo.Hits, BasicEmu.HookCalls[BasicEmuHook_Fin]);
   const uint32_t Searches = BasicEmu.HookCalls[BasicEmuHook_PtrGet] + BasicEmu.HookCalls[BasicEmuHook_VarSearch];
   if (Searches) Serial.printf(PSTR("  variables remembered: %lu of %lu searches\n"), BasicEmu.VarHits, Searches);
   if (!tcpuPcHist || !tcpuPcSamples) return;
   // each PC with 0.1% of the samples or more; the rest summed
   uint32_t Rest = tcpuPcSamples;
   Serial.printf(PSTR("  6502 PCs: %lu samples, one each %u cycles emulated\n"), tcpuPcSamples, TCPU_RunCycles);
   for (unsigned i = 0; i < TCPU_PcBuckets; i++)
   {
      const uint32_t N = tcpuPcHist[i];
      if ((uint64_t)N * 1000 < tcpuPcSamples) continue;
      Rest -= N;
      if (i >= TCPU_PcRoms) Serial.printf(PSTR("  pc $%02x00-$%02xff %lu\n"), i - TCPU_PcRoms, i - TCPU_PcRoms, N);
      else
      {
         const unsigned At = i < 0x800 ? 0xa000 + (i << 2) : 0xe000 + ((i - 0x800) << 2);
         Serial.printf(PSTR("  pc $%04x-$%04x %lu\n"), At, At + 3, N);
      }
   }
   Serial.printf(PSTR("  pc other %lu\n"), Rest);
}

FLASHMEM static void TCPU_Slice()
{
   uint32_t SliceAt = ARM_DWT_CYCCNT;
   uint32_t Began = micros();
   TCPU_Phi2(false);
   while (tcpuState == TCPU_Running)
   {
      const uint32_t Ran = micros() - Began;
      if (Ran >= TCPU_SliceuS && (!(tcpuCpu.P & CPU6502_I) || Ran >= TCPU_SliceSEIuS)) break;
      TCPU_IrqUpdate();
      if (tcpuTurbo.Changed)
      {
         tcpuTurbo.Changed = false;
         const bool Ntsc = MeasuredVidStd == rvtcNTSC;
         TeensyCPUPaceSet(&tcpuPace, &tcpuTurbo, Ntsc ? NTSCBusFreq : PALBusFreq, Ntsc ? 263 * 65 : 312 * 63,
                          tcpuScreenOn, micros(), tcpuCpu.Cycles);
         BasicEmu.RomFloat = tcpuPace.Rate != 0;   // a set speed runs BASIC's float routines in the ROM, cycle for cycle
      }
      // the budget varies by up to 127 cycles, so a loop of 2048 cycles is not sampled at one PC
      tcpuPcJitter = tcpuPcJitter * 1103515245u + 12345u;
      const uint32_t Budget = TCPU_RunCycles - 64 + (tcpuPcJitter >> 25);
      uint64_t Until = tcpuCpu.Cycles + Budget;
      if (tcpuPace.Rate)
      {
         const uint64_t Allowed = TeensyCPUPaceAllowed(&tcpuPace, micros(), tcpuCpu.Cycles);
         if (Allowed <= tcpuCpu.Cycles)   // ahead of the selected speed: wait, the IRQ timer still checked
         {
            if (Ran >= TCPU_SliceuS) break;   // even with I set: waiting needs no unbroken slice
            continue;
         }
         if (Allowed < Until) Until = Allowed;
      }
      uint32_t RunAt = ARM_DWT_CYCCNT;
      tcpuProf.In = TCPU_InRun;
      Cpu6502Stop Stop = BasicEmuRun(&tcpuCpu, Until);
      tcpuProf.In = TCPU_InSlice;
      tcpuProf.Run += ARM_DWT_CYCCNT - RunAt;
      if (tcpuHandBack && Stop == Cpu6502_Budget) break;
      if (Stop == Cpu6502_Budget && (!tcpuPace.Rate || tcpuCpu.Cycles >= tcpuPcNextAt))
      {
         tcpuPcNextAt = tcpuCpu.Cycles + Budget;
         if (tcpuProf.On && tcpuPcHist && tcpuCpu.Cycles != BasicEmu.HookEnd)
         {
            tcpuPcHist[TCPU_PcBucket(tcpuCpu.PC)]++;
            tcpuPcSamples++;
         }
      }
      // here rather than by Cpu6502TakeNmi, whose check runs before every block
      if (Stop == Cpu6502_Budget && tcpuNmis)
      {
         tcpuNmis--;
         Cpu6502Interrupt(&tcpuCpu, CPU6502_VECTOR_NMI, 0);
         tcpuCpu.Cycles += 7;
      }
      if (Stop == Cpu6502_Jam && tcpuCpu.PC == TEENSY_CPU_LINE)
      {
         TCPU_ProfBegin();
         TeensyCPUStep(&tcpuCpu);
      }
      else if (Stop == Cpu6502_Jam && tcpuCpu.PC == TEENSY_CPU_MAIN)
      {
         TCPU_ProfEnd();
         if (tcpuProgram && TeensyCPUWaiting())
         {
            TeensyCPUPutProgram(tcpuProgram, tcpuProgramLen);
            TeensyCPUType("RUN");
            free(tcpuProgram);
            tcpuProgram = NULL;
         }
         TeensyCPUStep(&tcpuCpu);
      }
      else if (Stop != Cpu6502_Budget) TCPU_Fail(Stop == Cpu6502_Jam ? "the 6502 met a JAM" : "the 6502 met ANE or LXA, which it does not run");
   }
   if (tcpuHandBack && tcpuState == TCPU_Running)
   {
      TCPU_Phi2(true);   // the resume code is served from IO2 by isrPHI2
      TCPU_HandBack();
      tcpuFlushAtuS = micros();
   }
   if (tcpuState == TCPU_Running && micros() - tcpuFlushAtuS >= TCPU_FlushuS)
   {
      uint32_t FlushAt = ARM_DWT_CYCCNT;
      tcpuProf.In = TCPU_InFlush;
      BasicEmuFlushVideo();
      TCPU_RunOut();
      uint8_t Count;
      if (tcpuParked && tcpuState == TCPU_Running && TCPU_Dma(DMA_READ, TCPU_ParkFlag, &Count, 1))
      {
         tcpuNmis += (uint8_t)(Count - tcpuNmiCount);
         tcpuNmiCount = Count;
      }
      tcpuProf.In = TCPU_InSlice;
      tcpuProf.Flush += ARM_DWT_CYCCNT - FlushAt;
      tcpuFlushAtuS = micros();
   }
   TCPU_Phi2(true);
   TCPU_RunOut();
   tcpuProf.Slice += ARM_DWT_CYCCNT - SliceAt;
}

// The 6510's writes to $D030/$D031 as the turbo registers take them; a request for speed that
// stands for TCPU_TakeoverDelayuS moves the program to the emulator
FLASHMEM static void TCPU_NativePoll()
{
   for (uint8_t Head = tcpuSnoopHead; tcpuSnoopTail != Head;)
   {
      if ((uint8_t)(Head - tcpuSnoopTail) > 16) tcpuSnoopTail = (uint8_t)(Head - 16);   // lapped: the last 16 stand
      const uint16_t E = tcpuSnoopLog[tcpuSnoopTail++ & 15];
      if (!TeensyCPUTurboWrite(&tcpuTurbo, (uint16_t)(0xd030 + (E >> 8)), (uint8_t)E)) continue;
      tcpuWant = tcpuTurbo.Speed != 0;
      tcpuWantAtuS = micros();
   }
   if (tcpuWant && micros() - tcpuWantAtuS >= TCPU_TakeoverDelayuS)
   {
      tcpuWant = false;
      TCPU_TakeOver();
   }
}

FLASHMEM void PollingHndlr_TeensyCPU()
{
   if (tcpuState == TCPU_Waiting && fBusSnoop != &HandshakeSnoop) TCPU_Start();
#ifdef Fab04_REU
   if (tcpuReu) PollingHndlr_REU();   // an SD-backed REU's write-back
#endif
   if (tcpuState == TCPU_Native)
   {
      TCPU_NativePoll();
      if (tcpuState == TCPU_Native)
      {
         if (vio != NULL) PollingHndlr_TDrive();   // the 6510's LOAD and SAVE
         return;
      }
   }
   tcpuDid = false;
   if (tcpuState == TCPU_Running) TCPU_Slice();
   if (vio != NULL) TD_PollCommon(tcpuDid);
}
