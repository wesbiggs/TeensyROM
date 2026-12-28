// MIT License
// 
// Copyright (c) 2023 Travis Smith
// 
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software 
// and associated documentation files (the "Software"), to deal in the Software without 
// restriction, including without limitation the rights to use, copy, modify, merge, publish, 
// distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom 
// the Software is furnished to do so, subject to the following conditions:
// 
// The above copyright notice and this permission notice shall be included in all copies or 
// substantial portions of the Software.
// 
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING 
// BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND 
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, 
// DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, 
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

#define DEBUG_MEMLOC   FLASHMEM

void IO1Hndlr_Debug(uint8_t Address, bool R_Wn);  
void PollingHndlr_Debug();                           
void InitHndlr_Debug();
static void FTReset();

stcIOHandlers IOHndlr_Debug =
{
  "Debug",             //Name of handler
  &InitHndlr_Debug,    //Called once at handler startup
  &IO1Hndlr_Debug,     //IO1 R/W handler
  NULL,                //IO2 R/W handler
  NULL,                //ROML Read handler, in addition to any ROM data sent
  NULL,                //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_Debug, //Polled in main routine
  NULL,                //called at the end of EVERY c64 cycle
};

extern uint8_t ASIDidToReg[];

//MIDI input handlers for Debug _________________________________________________________________________

DEBUG_MEMLOC void DbgOnNoteOff(uint8_t channel, uint8_t note, uint8_t velocity)
{
   Serial.printf("8x Note Off, ch=%d, note=%d, velocity=%d\n", channel, note, velocity);
}

DEBUG_MEMLOC void DbgOnNoteOn(uint8_t channel, uint8_t note, uint8_t velocity)
{   
   Serial.printf("9x Note On, ch=%d, note=%d, velocity=%d\n", channel, note, velocity);
}

DEBUG_MEMLOC void DbgOnAfterTouchPoly(uint8_t channel, uint8_t note, uint8_t velocity)
{
   Serial.printf("Ax After Touch Poly, ch=%d, note=%d, velocity=%d\n", channel, note, velocity);
}

DEBUG_MEMLOC void DbgOnControlChange(uint8_t channel, uint8_t control, uint8_t value)
{
   Serial.printf("Bx Control Change, ch=%d, control=%d, value=%d\n", channel, control, value);
}

DEBUG_MEMLOC void DbgOnProgramChange(uint8_t channel, uint8_t program)
{   
   Serial.printf("Cx Program Change, ch=%d, program=%d\n", channel, program);
}

DEBUG_MEMLOC void DbgOnAfterTouch(uint8_t channel, uint8_t pressure)
{   
   Serial.printf("Dx After Touch, ch=%d, pressure=%d\n", channel, pressure);
}

DEBUG_MEMLOC void DbgOnPitchChange(uint8_t channel, int pitch) 
{
   Serial.printf("Ex Pitch Change, ch=%d, (int)pitch=%d\n", channel, pitch);
}

// F0 SysEx single call, message larger than buffer is truncated
DEBUG_MEMLOC void DbgOnSystemExclusive(uint8_t *data, unsigned int size) 
{
   Serial.printf("\nSysEx: size=%d, data=", size);
   for(uint16_t Cnt=0; Cnt<size; Cnt++) Serial.printf(" $%02x", data[Cnt]);
   Serial.println();
   
   // Implemented based on:   http://paulus.kapsi.fi/asid_protocol.txt
   
   unsigned int NumRegs = 0; //number of regs to write
   
   if(data[0] != 0xf0 || data[1] != 0x2d || data[size-1] != 0xf7)
   {
      Serial.println("-->Invalid ASID/SysEx format");
      return;
   }
   switch(data[2])
   {
      case 0x4c:
         Serial.println("Start playing");
         break;
      case 0x4d:
         Serial.println("Stop playback");
         break;
      case 0x4f:
         //display characters
         data[size-1] = 0; //replace 0xf7 with term
         Serial.printf("Display chars: \"%s\"\n", data+3);
         break;
      case 0x4e:
         //SID1 reg data
         Serial.println("SID1 reg data");
         for(uint8_t maskNum = 0; maskNum < 4; maskNum++)
         {
            for(uint8_t bitNum = 0; bitNum < 7; bitNum++)
            {
               if(data[3+maskNum] & (1<<bitNum))
               { //reg is to be written
                  uint8_t RegVal = data[11+NumRegs];
                  if(data[7+maskNum] & (1<<bitNum)) RegVal |= 0x80;
                  NumRegs++;
                  Serial.printf("#%d: reg $%02x = $%02x\n", NumRegs, ASIDidToReg[maskNum*7+bitNum], RegVal);
               }
            }
         }
         if(12+NumRegs > size)
         {
            Serial.println("-->More regs flagged than data available");    
         }
         break;
      default:
         Serial.printf("-->Unexpected msg type: $%02x\n", data[2]);
   }
}

DEBUG_MEMLOC void DbgOnTimeCodeQuarterFrame(uint8_t data)
{
   Serial.printf("F1 TimeCodeQuarterFrame, data=%d\n", data);
   //could decode this, see example
}

DEBUG_MEMLOC void DbgOnSongPosition(uint16_t beats)       
{
   Serial.printf("F2 Song Position, (uint)beats=%d\n", beats);
}

DEBUG_MEMLOC void DbgOnSongSelect(uint8_t songnumber)     
{
   Serial.printf("F3 Song Select, songnumber=%d\n", songnumber);
}

DEBUG_MEMLOC void DbgOnTuneRequest(void)
{
   Serial.printf("F6 TuneRequest\n");
}

// F8-FF (except FD)
DEBUG_MEMLOC void DbgOnRealTimeSystem(uint8_t realtimebyte)     
{
   Serial.printf("%02x Real Time: ", realtimebyte);
   switch(realtimebyte)
   {
      case 0xF8:
         Serial.print("Timing Clock");
         break;
      case 0xF9:
         Serial.print("Measure End");
         break;
      case 0xFA:
         Serial.print("Start");
         break;
      case 0xFB:
         Serial.print("Continue");
         break;
      case 0xFC:
         Serial.print("Stop");
         break;
      case 0xFE:
         Serial.print("Active Sensing");
         break;
      case 0xFF:
         Serial.print("Reset");
         break;
      default:
         Serial.print("Unknown");
         break;
   }         
   Serial.println();
}

//______________________________________________________________________________________________

DEBUG_MEMLOC void InitHndlr_Debug()
{
   usbHostMIDI.setHandleNoteOff             (DbgOnNoteOff);             // 8x
   usbHostMIDI.setHandleNoteOn              (DbgOnNoteOn);              // 9x
   usbHostMIDI.setHandleAfterTouchPoly      (DbgOnAfterTouchPoly);      // Ax
   usbHostMIDI.setHandleControlChange       (DbgOnControlChange);       // Bx
   usbHostMIDI.setHandleProgramChange       (DbgOnProgramChange);       // Cx
   usbHostMIDI.setHandleAfterTouch          (DbgOnAfterTouch);          // Dx
   usbHostMIDI.setHandlePitchChange         (DbgOnPitchChange);         // Ex
   usbHostMIDI.setHandleSystemExclusive     (DbgOnSystemExclusive);     // F0   
   usbHostMIDI.setHandleTimeCodeQuarterFrame(DbgOnTimeCodeQuarterFrame);// F1
   usbHostMIDI.setHandleSongPosition        (DbgOnSongPosition);        // F2
   usbHostMIDI.setHandleSongSelect          (DbgOnSongSelect);          // F3
   usbHostMIDI.setHandleTuneRequest         (DbgOnTuneRequest);         // F6
   usbHostMIDI.setHandleRealTimeSystem      (DbgOnRealTimeSystem);      // F8-FF (except FD)
   // not catching F4, F5, F7 (end of SysEx), and FD                  

   usbDevMIDI.setHandleNoteOff             (DbgOnNoteOff);             // 8x
   usbDevMIDI.setHandleNoteOn              (DbgOnNoteOn);              // 9x
   usbDevMIDI.setHandleAfterTouchPoly      (DbgOnAfterTouchPoly);      // Ax
   usbDevMIDI.setHandleControlChange       (DbgOnControlChange);       // Bx
   usbDevMIDI.setHandleProgramChange       (DbgOnProgramChange);       // Cx
   usbDevMIDI.setHandleAfterTouch          (DbgOnAfterTouch);          // Dx
   usbDevMIDI.setHandlePitchChange         (DbgOnPitchChange);         // Ex
   usbDevMIDI.setHandleSystemExclusive     (DbgOnSystemExclusive);     // F0   
   usbDevMIDI.setHandleTimeCodeQuarterFrame(DbgOnTimeCodeQuarterFrame);// F1
   usbDevMIDI.setHandleSongPosition        (DbgOnSongPosition);        // F2
   usbDevMIDI.setHandleSongSelect          (DbgOnSongSelect);          // F3
   usbDevMIDI.setHandleTuneRequest         (DbgOnTuneRequest);         // F6
   usbDevMIDI.setHandleRealTimeSystem      (DbgOnRealTimeSystem);      // F8-FF (except FD)

   FTReset();
}

//The float hand-off test ______________________________________________________________________
// For measuring, on hardware, what answering a BASIC float routine from the cartridge costs: the
// C64 (Source/C64/FloatHandoff) writes a command to $DEF0, the TR holds it by DMA, and
// PollingHndlr_Debug reads the zero page, runs the port in BasicAccel/CbmFloat.h, writes the
// result back and lets the C64 go. The C64 times the hold and checks the result against the ROM.
// Only this handler answers these addresses, and only while it is the active one.

#define CBM_FLOAT_FN    FLASHMEM
#define CBM_FLOAT_DATA  PROGMEM
#include "../../../BasicAccel/CbmFloat.h"

#define FTReg_First  0xf0
enum FTRegs
{
   FTReg_Command = 0xf0, // W: command, R: status
   FTReg_Routine = 0xf1, // W/R: the routine FTCmd_Routine runs, FTRoutines index
   FTReg_A       = 0xf2, // R: the result's A, X, Y, P and Set (lo, hi)
   FTReg_FloatLo = 0xf2, // W: FTHoldCycled's floating phase, uS (lo, hi)
   FTReg_DriveLo = 0xf4, // W: FTHoldCycled's driven phase, uS (lo, hi)
   FTReg_LatencyLo = 0xf8, // R: nS from the command write to thread mode taking it up
   FTReg_ComputeLo = 0xfa, // R: nS in the port
   FTReg_WorkLo    = 0xfc, // R: nS from taking it up to letting the C64 go
   //$fe is rRegIOHSwapPoll during a handler swap
   FTReg_Ident   = 0xff, // R: FTIdent
};
#define FTIdent  'F'

enum FTCommands
{
   FTCmd_PingPoll = 1, // no hold: thread mode sets the status, the C64 polls for it
   FTCmd_PingHalt = 2, // hold the C64, take it up in thread mode, let it go
   FTCmd_Routine  = 3, // hold, read the zero page, run the routine, write back, let go
};

enum FTStatuses
{
   FTSt_Idle, FTSt_Busy, FTSt_Done, FTSt_Native, FTSt_DMAFailed, FTSt_NoDMA, FTSt_BadCommand, FTSt_HoldCapped, FTSt_NoRaster,
};

static CbmFloatResult (* const FTRoutines[])(CbmCpu *) PROGMEM = { CbmFAddT, CbmFSubT, CbmFMultT, CbmFDivT, CbmQint, CbmAyint };

volatile uint8_t FTRegs[0x100 - FTReg_First];
volatile uint8_t FTPending;
volatile uint32_t FTCommandCyc;

static FLASHMEM void FTReset()
{
   memset((void *)FTRegs, 0, sizeof FTRegs);
   FTRegs[FTReg_Ident - FTReg_First] = FTIdent;
   FTPending = 0;
}

static FLASHMEM void FTPut16(uint8_t Reg, uint32_t Cycles)
{
   uint32_t nS = (uint64_t)Cycles * 1000 / (F_CPU_ACTUAL / 1000000);
   if (nS > 0xffff) nS = 0xffff;
   FTRegs[Reg - FTReg_First] = nS;
   FTRegs[Reg - FTReg_First + 1] = nS >> 8;
}

#ifdef Fab04_FullDMACapable
// The zero page the routines read and write, in the spans DMA moves: $22-$2A and $56-$70
static const uint8_t FTSpanFirst[2] PROGMEM = { 0x22, 0x56 };
static const uint8_t FTSpanLen[2] PROGMEM = { 9, 27 };

// The C64 is already held when this runs: DMA_S_StartImmediate asserted on the read cycle after
// its write to $DEF0. PerformDMA would start over with the safe freeze, which waits for a write
// then a read the held 6510 never makes, and so sits out DMA_TIMEOUT_CYCLES (5 mS) per span.
static FLASHMEM bool FTTransfer(DMA_Trans_RnW RnW, uint16_t First, uint8_t *Buffer, uint32_t Len)
{
   SetUpDMA(RnW, First, Buffer, Len, DMA_ADDR_INCREMENT);
   DMA_State = DMA_S_TransferReady;
   return FinishDMA();
}

// The emulator benchmark: $DEF1 = 6 to 9, then command 3. With the C64 held, it reads the C64's
// BASIC and KERNAL ROMs by DMA, boots them in BasicAccel/EmuBench.h, runs SinePlot.bas there to
// the end, and writes what it took to $C000 + 32 x (routine - 6) (FTBench below). 6 and 7 run the
// emulator from flash, 8 and 9 from ITCM; 6 and 8 emulate the float routines, 7 and 9 answer them
// in C. It is the work tools/basic-accel/emu_model.c does with --speed 1 --read 0 --write 0
// --hook 0, so the two compare directly. 10 is 9 run live: what the plot draws, and the VIC
// registers it sets, go to this C64 by DMA as it runs (emu_model.c's --live), so the C64 shows the
// plot when it gets its CPU back. The C64 stays held for the whole run, a few seconds, and
// loop() with it: USB, TCP and the rest wait. The ~96 KB of state is on the heap (RAM2) for the
// run only.
#define FTBenchRoutine  6
#define FTBenchLive     10
// $DEF1 = FTHoldRoutine + N, then command 3: hold the C64 for N seconds with nothing on the bus,
// then let it go. TeensyCPU's first version held it for seconds at a time, and the C64's RAM lost
// bits doing so, on a C64 and a C128; a bare hold of 2 s does it too. FTHoldFixed + N holds as
// long reading one address all the while, so the bus never floats; FTHoldSweep + N reads through
// 4 KB, which also refreshes every DRAM row. N is 1 to 63.
// FTHoldCycle + N (N 1 to 47) holds in turns of $DEF2/3 uS with nothing on the bus, then
// $DEF4/5 uS reading one address, until it has floated N seconds in all (or FTHoldCapuS has
// passed: FTSt_HoldCapped). With $DEF2/3 zero it reads one address for N seconds instead, the
// control with no floating phase. Each driven turn is at least one DMA transfer, whose set-up
// and release leave a few cycles floating too.
// The hold damages the program that asked for it, so its RAM is read before and after: the
// changes go to Serial, their count to $DEF2/3, and everything but the screen DMAHoldTest
// shows them on ($0400-$07FF, $2000-$3FFF) is put back, counted at $DEF4/5. RAM under the ROMs
// and I/O is not checked.
#define FTHoldRoutine   16
#define FTHoldCycle     80
#define FTHoldCapuS     120000000u
#define FTHoldFixed     128
#define FTHoldSweep     192
#define FTHoldChunk     4096
#define FTHoldAt        0x8000

struct FTSpan { uint16_t First; uint16_t Len; };
static const FTSpan FTChecked[] = { { 0x0000, 0xa000 }, { 0xc000, 0x1000 } };
static const FTSpan FTRepaired[] = { { 0x0000, 0x0400 }, { 0x0800, 0x1800 }, { 0x4000, 0x6000 }, { 0xc000, 0x1000 } };
#define FTCheckedLen    0xb000
#define FTListed        16

static FLASHMEM bool FTDma(bool Read, uint16_t First, uint8_t *Buf, uint32_t Len, bool Fixed)
{
   SetUpDMA(Read ? DMA_READ : DMA_WRITE, First, Buf, Len, Fixed ? DMA_ADDR_FIXED : DMA_ADDR_INCREMENT);
   DMA_State = DMA_S_TransferReady;
   return FinishDMA();
}

static FLASHMEM bool FTSnapshot(uint8_t *Snap)
{
   for (const FTSpan &S : FTChecked)
   {
      if (!FTDma(true, S.First, Snap, S.Len, false)) return false;
      Snap += S.Len;
   }
   return true;
}

// What the hold changed since FTSnapshot, on Serial, and RAM put back outside the screen
static FLASHMEM bool FTCompareRepair(const uint8_t *Snap, uint8_t *Buf)
{
   uint32_t Changed = 0, Ups = 0, Downs = 0, Repaired = 0;
   uint16_t ByRow[256] = {};
   const uint8_t *Was = Snap;
   for (const FTSpan &S : FTChecked)
      for (uint32_t Off = 0; Off < S.Len; Off += FTHoldChunk)
      {
         const uint16_t First = S.First + Off;
         if (!FTDma(true, First, Buf, FTHoldChunk, false)) return false;
         for (uint32_t i = 0; i < FTHoldChunk; i++, Was++)
         {
            if (Buf[i] == *Was) continue;
            const uint16_t Addr = First + i;
            Ups += __builtin_popcount(Buf[i] & ~*Was);
            Downs += __builtin_popcount(*Was & ~Buf[i]);
            ByRow[Addr & 0xff]++;
            bool Screen = (Addr >= 0x0400 && Addr < 0x0800) || (Addr >= 0x2000 && Addr < 0x4000);
            if (!Screen) Repaired++;
            if (Changed++ < FTListed) Serial.printf("  $%04x: $%02x -> $%02x\n", Addr, *Was, Buf[i]);
         }
      }
   Serial.printf("Debug: %lu of %u bytes changed, %lu bits 0->1, %lu bits 1->0, %lu put back; by low address byte:\n",
      Changed, FTCheckedLen, Ups, Downs, Repaired);
   for (int Row = 0; Row < 256; Row++)
      if (ByRow[Row]) Serial.printf("  $xx%02x: %u\n", Row, ByRow[Row]);
   for (const FTSpan &S : FTRepaired)
      if (!FTDma(false, S.First, (uint8_t *)Snap + (S.First >= 0xc000 ? S.First - 0x2000 : S.First), S.Len, false)) return false;
   const uint16_t Counts[2] = { (uint16_t)(Changed > 0xffff ? 0xffff : Changed), (uint16_t)Repaired };
   memcpy((void *)&FTRegs[FTReg_FloatLo - FTReg_First], Counts, sizeof Counts);
   return true;
}

static FLASHMEM uint8_t FTHold(uint32_t Seconds, int Reads)  // Reads: 0 none, 1 fixed, 2 sweep
{
   static const char *const Kind[3] = { "nothing on the bus", "reading one address", "reading through 4 KB" };
   uint8_t *Buf = Reads ? (uint8_t *)malloc(FTHoldChunk) : NULL;
   if (Reads && !Buf) return FTSt_BadCommand;
   Serial.printf("Debug: holding the C64 for %lu s, %s\n", Seconds, Kind[Reads]);
   uint32_t Began = millis(), Chunks = 0, Failed = 0;
   while (millis() - Began < Seconds * 1000)
   {
      if (!Reads) continue;
      SetUpDMA(DMA_READ, FTHoldAt, Buf, FTHoldChunk, Reads == 1 ? DMA_ADDR_FIXED : DMA_ADDR_INCREMENT);
      DMA_State = DMA_S_TransferReady;
      if (!FinishDMA()) Failed++;
      Chunks++;
   }
   free(Buf);
   Serial.printf("Debug: letting the C64 go (%lu reads of %u bytes, %lu failed)\n", Chunks, FTHoldChunk, Failed);
   return Failed ? FTSt_DMAFailed : FTSt_Done;
}
static FLASHMEM uint8_t FTHoldCycled(uint32_t Seconds)
{
   const uint32_t FloatuS = FTRegs[FTReg_FloatLo - FTReg_First] | FTRegs[FTReg_FloatLo - FTReg_First + 1] << 8;
   const uint32_t DriveuS = FTRegs[FTReg_DriveLo - FTReg_First] | FTRegs[FTReg_DriveLo - FTReg_First + 1] << 8;
   uint8_t *Buf = (uint8_t *)malloc(FTHoldChunk);
   uint8_t *Snap = (uint8_t *)malloc(FTCheckedLen);
   if (!Buf || !Snap || !FTSnapshot(Snap))
   {
      free(Buf);
      free(Snap);
      return Buf && Snap ? FTSt_DMAFailed : FTSt_BadCommand;
   }
   if (FloatuS) Serial.printf("Debug: holding the C64 until it has floated %lu s, in turns of %lu uS floating, %lu uS driven\n", Seconds, FloatuS, DriveuS);
   else Serial.printf("Debug: holding the C64 for %lu s, reading one address throughout\n", Seconds);
   const uint32_t Began = micros(), TargetuS = Seconds * 1000000u;
   uint32_t FloatingTotal = 0, Turns = 0, Chunks = 0, Failed = 0;
   bool Capped = false;
   while (FloatuS ? FloatingTotal < TargetuS && !(Capped = micros() - Began >= FTHoldCapuS) : micros() - Began < TargetuS)
   {
      if (FloatuS)
      {
         const uint32_t ThisFloat = FloatuS < TargetuS - FloatingTotal ? FloatuS : TargetuS - FloatingTotal;
         const uint32_t FloatBegan = micros();
         while (micros() - FloatBegan < ThisFloat) {}
         FloatingTotal += micros() - FloatBegan;
      }
      const uint32_t DriveBegan = micros();
      const uint32_t ThisDrive = FloatuS ? DriveuS : FTHoldChunk;
      uint32_t Driven = 0;
      do
      {
         const uint32_t Left = ThisDrive > Driven ? ThisDrive - Driven : 1;   // uS, and about one cycle, one byte, each
         if (!FTDma(true, FTHoldAt, Buf, Left < FTHoldChunk ? Left : FTHoldChunk, true)) Failed++;
         Chunks++;
      } while ((Driven = micros() - DriveBegan) < ThisDrive);
      Turns++;
   }
   const uint32_t WalluS = micros() - Began;
   Serial.printf("Debug: %lu turns, floating %lu.%03lu s of %lu.%03lu (%lu%%), %lu reads, %lu failed\n",
      Turns, FloatingTotal / 1000000, FloatingTotal / 1000 % 1000, WalluS / 1000000, WalluS / 1000 % 1000,
      (uint32_t)((uint64_t)FloatingTotal * 100 / WalluS), Chunks, Failed);
   if (!FTCompareRepair(Snap, Buf)) Failed++;
   free(Buf);
   free(Snap);
   Serial.printf("Debug: letting the C64 go%s\n", Capped ? ", at the time limit" : "");
   return Failed ? FTSt_DMAFailed : Capped ? FTSt_HoldCapped : FTSt_Done;
}
// The race-the-beam test (Source/C64/DMARaceTest): whether DMA from the cartridge can land one VIC
// register write in every bus cycle, each on the cycle it was meant for. $DEF1 = FTRaceRoutine +
// mode, then command 3. With the C64 held, every cycle for FTRaceSeconds is driven: a write to the
// mode's register, or a read of $D012 where the mode writes nothing, and nothing where BA is low.
// It runs here in thread mode with interrupts off, not in isrPHI2, so the PHI2 path is unchanged;
// USB, TCP and the main loop wait out the run.
// A write's place on the screen comes from counting bus cycles from the cycle $D012 turns
// FTRaceSyncLine, never from a raster read, so a cycle the count misses shifts the picture. Each
// frame, $D012 is read again on the two cycles either side of that turn: a frame where either
// read is off is a slip, counted, and synced afresh so the picture recovers.
// The loop runs from flash, not ITCM: this build has under 200 bytes of ITCM left before the next
// 32 KB bank, which would cost the stack 32 KB. With interrupts off nothing else runs, so the
// cache keeps it once it has run: the frame is measured only after a sync that warms it, and the
// first frame's counts, which pay for the misses, are dropped.
#define FTRaceRoutine   11
enum FTRaceModes { FTRace_BorderBars, FTRace_BackBars, FTRace_BorderChecker, FTRace_ReadsOnly, FTRace_Modes };
#define FTRaceSeconds   10
#define FTRaceSyncLine  250      // once a frame on PAL and NTSC, below the last badline ($F7)
#define FTRaceResults   0xc000
#define FTRaceMaxFrame  20000    // bus cycles: longer than any VIC-II frame (PAL 19,656)
#define FTRaceEdgeSpins 20000    // Phi2 polls, tens of uS, before the bus counts as stopped

// What the C64 reads at FTRaceResults; the last two counts are the last whole frame's
struct FTRaceOut { uint8_t Mode, CyclesPerLine; uint16_t Lines, Frames, Slips, Late, Skipped, Written, BusnS; };
static_assert(sizeof(struct FTRaceOut) == 16, "the C64 reads 16 bytes");

// The three VIC-II frame shapes, by bus cycles a frame
static const struct { uint16_t FrameCycles; uint8_t CyclesPerLine; uint16_t Lines; } FTRaceShapes[] PROGMEM =
   { { 63 * 312, 63, 312 }, { 65 * 263, 65, 263 }, { 64 * 262, 64, 262 } };   // PAL, NTSC, old NTSC (6567R56A)

__attribute__((always_inline)) static inline bool FTRacePhi2(bool High)
{
   for (uint32_t Spins = FTRaceEdgeSpins; Spins; Spins--)
      if ((GP6_Phi2(ReadGPIO6) != 0) == High) return true;
   return false;
}

// To the next Phi2 fall, latched; false if the bus stopped. Took: DMAByte had the cycle, so Phi2
// is already high; else BA turned it away early in Phi2 low.
__attribute__((always_inline)) static inline bool FTRaceNext(bool Took, uint32_t *Fall)
{
   if (!Took && !FTRacePhi2(true)) return false;
   if (!FTRacePhi2(false)) return false;
   StartCycCnt = *Fall = ARM_DWT_CYCCNT;
   return true;
}

// One cycle, from its Phi2 fall, as DMAByte does it; false if BA held the bus for the VIC
__attribute__((always_inline)) static inline bool FTRaceCycle(bool Read, uint16_t Addr, uint8_t *Data)
{
   DMA_RnW = Read;
   DMA_FixC64Addr = true;
   DMA_StartAddr = Addr;
   return DMAByte(Data);
}

// Reads $D012 every cycle until one reads FTRaceSyncLine straight after one that read the line
// before. Returns inside that cycle, after its read; *Cycles counts the cycles it took.
__attribute__((noinline)) FLASHMEM static bool FTRaceSync(uint32_t *Fall, uint32_t *Cycles)
{
   bool PrevOk = false;
   uint8_t Prev = 0, Line;
   for (uint32_t N = 0; N < 2 * FTRaceMaxFrame; N++)
   {
      if (N && !FTRaceNext(PrevOk, Fall)) return false;
      const bool Took = FTRaceCycle(true, 0xd012, &Line);
      if (Took && PrevOk && Prev == FTRaceSyncLine - 1 && Line == FTRaceSyncLine)
      {
         *Cycles = N;
         return true;
      }
      PrevOk = Took;
      Prev = Line;
   }
   return false;
}

__attribute__((always_inline)) static inline void FTRaceCount(uint16_t *To) { if (*To != 0xffff) (*To)++; }

// Entered with the C64 held and nothing driving the bus, interrupts off
__attribute__((noinline)) FLASHMEM static uint8_t FTRaceRun(uint8_t Mode, struct FTRaceOut *Out)
{
   const uint16_t Reg = Mode == FTRace_BackBars ? 0xd021 : 0xd020;
   uint32_t Fall, Began, N;
   if (!FTRaceNext(false, &Fall)) return FTSt_DMAFailed;
   if (!FTRaceSync(&Fall, &N) || !FTRaceNext(true, &Fall) || !FTRaceSync(&Fall, &N)) return FTSt_NoRaster;
   Began = Fall;
   if (!FTRaceNext(true, &Fall) || !FTRaceSync(&Fall, &N)) return FTSt_NoRaster;
   const uint32_t FrameCycles = N + 1, FrameArm = Fall - Began;
   uint32_t Shape = 0;
   while (Shape < sizeof FTRaceShapes / sizeof FTRaceShapes[0] && FTRaceShapes[Shape].FrameCycles != FrameCycles) Shape++;
   Out->Lines = FrameCycles > 0xffff ? 0xffff : FrameCycles;   // what was counted, if no shape fits
   if (Shape == sizeof FTRaceShapes / sizeof FTRaceShapes[0]) return FTSt_NoRaster;
   const uint32_t Cpl = FTRaceShapes[Shape].CyclesPerLine, Lines = FTRaceShapes[Shape].Lines;
   Out->CyclesPerLine = Cpl;
   Out->Lines = Lines;
   const uint32_t Period = FrameArm / FrameCycles;
   Out->BusnS = CycTonS(Period);
   const uint32_t LateArm = Period * 3 / 2, Frames = FTRaceSeconds * (uint64_t)F_CPU_ACTUAL / FrameArm;

   uint32_t Line = FTRaceSyncLine, Cyc = 0, Frame = 0;
   uint16_t Skipped = 0, Written = 0;
   bool Took = true;
   for (;;)
   {
      const uint32_t Was = Fall;
      if (!FTRaceNext(Took, &Fall)) return FTSt_DMAFailed;
      if (Fall - Was > LateArm) FTRaceCount(&Out->Late);
      if (++Cyc == Cpl)
      {
         Cyc = 0;
         if (++Line == Lines) Line = 0;
         if (Line == FTRaceSyncLine)
         {
            Out->Frames = ++Frame;
            if (Frame == 1) Out->Late = Out->Slips = 0;
            Out->Skipped = Skipped;
            Out->Written = Written;
            Skipped = Written = 0;
            if (Frame >= Frames) return FTSt_Done;
         }
      }
      const bool Check = (Line == FTRaceSyncLine - 1 && Cyc == Cpl - 1) || (Line == FTRaceSyncLine && Cyc == 0);
      uint8_t Data;
      if (Check || Mode == FTRace_ReadsOnly)
      {
         Took = FTRaceCycle(true, 0xd012, &Data);
         if (Check && Took && Data != Line)
         {
            FTRaceCount(&Out->Slips);
            if (!FTRaceNext(Took, &Fall) || !FTRaceSync(&Fall, &N)) return FTSt_NoRaster;
            Line = FTRaceSyncLine;
            Cyc = 0;
            Out->Frames = ++Frame;   // the resync took up to a frame
            if (Frame == 1) Out->Late = Out->Slips = 0;
            Skipped = Written = 0;
            if (Frame >= Frames) return FTSt_Done;
            continue;
         }
      }
      else
      {
         Data = Mode == FTRace_BorderChecker ? (Cyc ^ Line) & 1 : Cyc & 15;
         Took = FTRaceCycle(false, Reg, &Data);
         if (Took) Written++;
      }
      if (!Took) Skipped++;
   }
}

// The mask in ITCM, as the build requires (Constraints.md). The C64 is held for all of it and every
// bus cycle is the loop's own, so no access waits on isrPHI2 meanwhile, though the loop is in flash.
// FTRaceRun is noinline so that it stays out of ITCM, which has no room for it.
MASKEDRUN static uint8_t FTRaceMasked(uint8_t Mode, struct FTRaceOut *Out)
{
   __disable_irq();
   const uint8_t Status = FTRaceRun(Mode, Out);
   __enable_irq();
   return Status;
}

static FLASHMEM uint8_t FTRace(uint32_t Mode)
{
   static const char Name[FTRace_Modes][16] PROGMEM = { "border bars", "background bars", "border checker", "reads only" };
   struct FTRaceOut Out;
   memset(&Out, 0, sizeof Out);
   Out.Mode = Mode;
   Serial.printf(PSTR("Debug: race test, %s, %u s with interrupts off\n"), Name[Mode], FTRaceSeconds);
   uint8_t Status = FTRaceMasked(Mode, &Out);
   Serial.printf(PSTR("Debug: %u frames of %u lines x %u cycles (%u nS a cycle), %u slips, %u late cycles; "
                 "last frame %u writes, %u cycles BA took; status %u\n"),
                 Out.Frames, Out.Lines, Out.CyclesPerLine, Out.BusnS, Out.Slips, Out.Late, Out.Written, Out.Skipped, Status);
   if (Status != FTSt_DMAFailed && !FTDma(false, FTRaceResults, (uint8_t *)&Out, sizeof Out, false)) Status = FTSt_DMAFailed;
   return Status;
}

#define FTBenchResults  0xc000
#define FTBenchMaxNs    60000000000ull

enum FTBenchStatuses { FTBench_Done, FTBench_TimeLimit, FTBench_Stopped, FTBench_NoMemory };

// What the C64 reads at FTBenchResults, 32 bytes a run
struct FTBench
{
   uint8_t Status;
   uint8_t IrqHundredths;
   uint16_t ElapsedmS;
   uint16_t Speed;           // emulated 6502 cycles per uS of emulating, whole part...
   uint8_t SpeedHundredths;  // ...and hundredths: the speed against a 1 MHz 6502
   uint8_t MipsHundredths;
   uint16_t Mips;            // emulated instructions per uS of emulating
   uint16_t HookCalls;       // to 65535
   uint32_t Bitmap;          // EmuBenchChecksum of $2000-$3F3F
   uint16_t BasicSum, KernalSum;  // the ROMs read from the C64, summed
   uint16_t StopPc;
   uint16_t HookNs;          // per answered call, on average
   uint16_t IrqPercent;      // of thread mode's time, interrupts took this much (and IrqHundredths) while
   uint16_t IrqNs;           // the C64 was held, this much at a time on average
   uint16_t HookmS;          // in the hooks, all told
   uint16_t LiveFailed;      // live writes whose DMA failed
};
static_assert(sizeof(struct FTBench) == 32, "the C64 reads 32 bytes a run");

#define BASIC_EMU_ON_HEAP
#define BASIC_EMU_HOOK_CLOCK() ARM_DWT_CYCCNT

#ifdef Fab04_TeensyCPU
// IOH_TeensyCPU.c runs FTBenchItcm's 6502 against the real C64. The firmware is one translation
// unit, so that copy has one bus, and it asks which of the two is running.
static bool TCPULive = false;
static bool TCPUIrq = false;   // CIA1 timer A's IRQ, timed by IOH_TeensyCPU.c
uint8_t TCPU_BusRead(uint16_t Addr);
void TCPU_BusWrite(uint16_t Addr, uint8_t Value);
#endif
#include "../../../BasicAccel/SinePlotPrg.h"

// The emulator from flash, and a second copy in ITCM, to show what fetching its code from flash
// costs. An experiment's: that copy is about 40 KB of RAM1 code, which crosses a bank and takes
// 32 KB from the stack. Cpu6502Exec, a second 22 KB opcode switch that only a declined hook
// reaches, stays in flash, as do the undocumented opcodes (Cpu6502Undoc).
namespace FTBenchFlash
{
#define CPU6502_FN       FLASHMEM
#define BASIC_EMU_FN     FLASHMEM
#define BASIC_EMU_CONST  PROGMEM
#define EMU_BENCH_FN     FLASHMEM
#include "../../../BasicAccel/EmuBench.h"
#include "DebugEmuBench.h"
}

namespace FTBenchItcm
{
#undef CBM_FLOAT_H
#undef CPU6502_H
#undef BASIC_EMU_H
#undef EMU_BENCH_H
#undef CBM_FLOAT_FN
#undef CBM_FLOAT_DATA
#undef CPU6502_FN
#undef CPU6502_EXEC_FN
#undef CPU6502_UNDOC_FN
#undef BASIC_EMU_FN
#undef BASIC_EMU_CONST
#undef EMU_BENCH_FN
#define CBM_FLOAT_FN     FASTRUN
#define CBM_FLOAT_DATA
#define CPU6502_FN       FASTRUN
#define CPU6502_EXEC_FN  FLASHMEM
#define CPU6502_UNDOC_FN FLASHMEM
#define BASIC_EMU_FN     FASTRUN
#define BASIC_EMU_CONST
#ifdef Fab04_TeensyCPU
// With TeensyCPU in the image RAM1 is short, so the benches' own code (EmuBench.h's run and model of
// the C64, EmuMicro.h, FTBenchRun) runs from flash: about 12 KB of ITCM. The core, the BasicEmu bus
// and the float routines stay in ITCM, which is all TeensyCPU runs; the bench's figures then include
// some flash fetches for the model's side of the bus.
#define EMU_BENCH_FN     FLASHMEM
#define EMU_BENCH_OWN_BUS
#else
#define EMU_BENCH_FN     FASTRUN
#endif
#include "../../../BasicAccel/EmuBench.h"
#ifdef Fab04_TeensyCPU
CPU6502_INLINE uint8_t BasicEmuBusRead(uint16_t Addr) { return TCPULive ? TCPU_BusRead(Addr) : EmuBenchRead(Addr); }
CPU6502_INLINE void BasicEmuBusWrite(uint16_t Addr, uint8_t Value)
{
   if (TCPULive) TCPU_BusWrite(Addr, Value);
   else EmuBenchWrite(Addr, Value);
}
CPU6502_INLINE bool Cpu6502IrqLine(void) { return TCPULive ? TCPUIrq : EmuBenchIrqLine(); }
CPU6502_INLINE bool Cpu6502TakeNmi(void) { return false; }
#endif
#include "DebugEmuBench.h"
#define EMU_MICRO_CONST  PROGMEM
#include "../../../BasicAccel/EmuMicro.h"
}

// isrPHI2 masked at its pin, for work that needs neither DMA nor the bus: only PHI2's mask bit,
// since the button and reset detect share the vector
static bool FTPhi2Off = false;

FLASHMEM static void FTPhi2(bool On)
{
   volatile uint32_t *Gpio = portOutputRegister(PHI2_PIN);
   const uint32_t Mask = digitalPinToBitMask(PHI2_PIN);
   if (!On)
   {
      Gpio[5] &= ~Mask;  // IMR, as the core's interrupt.c indexes it
      FTPhi2Off = true;
      return;
   }
   if (!FTPhi2Off) return;
   Gpio[6] = Mask;      // ISR: an edge from while it was masked would enter mid-cycle
   Gpio[5] |= Mask;
   FTPhi2Off = false;
   // The first entry finds LastCycCnt stale, takes itself for late and moves its timing to the
   // past (ISRs.c, nS_MaxAdj): no transfer starts until a second has seen a normal gap.
   for (int i = 0; i < 2; i++)
   {
      const uint32_t Seen = LastCycCnt, Began = ARM_DWT_CYCCNT;
      while (LastCycCnt == Seen && ARM_DWT_CYCCNT - Began < F_CPU_ACTUAL / 100000) {}  // 10 uS: PHI2 stopped
   }
}

// Thread mode's cycles that interrupts took, over 10 mS with the C64 held: a gap between two
// reads of the cycle counter longer than FTIrqGap is an interrupt. The loop's own iteration is
// far shorter, and an interrupt's entry and exit alone take about that long.
#define FTIrqGap  40
static FLASHMEM void FTBenchIrq(struct FTBench *Out)
{
   const uint32_t Window = F_CPU_ACTUAL / 100;
   uint32_t Start = ARM_DWT_CYCCNT, Prev = Start, Taken = 0, Count = 0;
   for (;;)
   {
      uint32_t Now = ARM_DWT_CYCCNT;
      if (Now - Prev > FTIrqGap)
      {
         Taken += Now - Prev;
         Count++;
      }
      Prev = Now;
      if (Now - Start >= Window) break;
   }
   uint32_t Share = (uint64_t)Taken * 10000 / (Prev - Start);
   Out->IrqPercent = Share / 100;
   Out->IrqHundredths = Share % 100;
   Out->IrqNs = Count ? (uint64_t)Taken * 1000 / (F_CPU_ACTUAL / 1000000) / Count : 0;
}

static FLASHMEM uint16_t FTBenchSum(const uint8_t *Data, uint32_t Len)
{
   uint16_t Sum = 0;
   while (Len--) Sum += *Data++;
   return Sum;
}

// EmuMicro.h's split of the ITCM emulator's time per instruction, to USB serial
static FLASHMEM __attribute__((noinline)) void FTMicro(const uint8_t *Roms)  // noinline: BasicEmu.h, BasicEmuHeapP
{
   using namespace FTBenchItcm;
   BasicEmuHeap = (BasicEmuState *)malloc(sizeof(BasicEmuState));
   EmuBenchHeap = (EmuBenchState *)malloc(sizeof(EmuBenchState));
   if (BasicEmuHeap && EmuBenchHeap)
   {
      BasicEmuInit(NULL, Roms, Roms + 0x2000, NULL, 0);
      memset(&EmuBenchC64, 0, sizeof EmuBenchC64);
      EmuMicroResult R;
      const bool Ok = EmuMicroRun(&R);
      const uint32_t Mhz = F_CPU_ACTUAL / 1000000;
      Serial.printf(PSTR("EmuMicro, ns and %lu MHz cycles a body instruction, the loop taken off%s\n"), Mhz,
                    Ok ? "" : PSTR(" (a case stopped early)"));
      Serial.printf(PSTR("  %-9s %7.2f ns a loop instruction\n"), EmuMicroCases[0].Name,
                    (double)R.Ns[0] / (double)R.Instructions[0]);
      for (unsigned c = 1; c < EMU_MICRO_CASES; c++)
      {
         const uint64_t C = EmuMicroBodyCentiNs(&R, c);
         Serial.printf(PSTR("  %-9s %7.2f ns %6.1f cycles\n"), EmuMicroCases[c].Name, C / 100.0, C * Mhz / 100000.0);
      }
      const double N = EMU_MICRO_ROUNDS * EMU_MICRO_BODY;
      Serial.printf(PSTR("  Cpu6502Read  %5.2f ns, Cpu6502Write %5.2f ns, each with its loop\n"), R.ReadNs / N, R.WriteNs / N);
   }
   else Serial.println(PSTR("EmuMicro: no memory"));
   free(BasicEmuHeap);
   free(EmuBenchHeap);
   BasicEmuHeap = NULL;
   EmuBenchHeap = NULL;
}

static uint16_t FTLiveFailed;

static FLASHMEM void FTLiveWrite(uint16_t Addr, uint8_t Value)
{
   if (!FTTransfer(DMA_WRITE, Addr, &Value, 1) && FTLiveFailed < 0xffff) FTLiveFailed++;
}

// Run: 0 to 3 for routines 6 to 9, 4 for the live run
static FLASHMEM uint8_t FTEmuBench(uint8_t Run)
{
   struct FTBench Out;
   memset(&Out, 0, sizeof Out);
   uint8_t *Roms = (uint8_t *)malloc(0x4000);
   uint8_t Status = FTSt_Done;
   if (!Roms) Out.Status = FTBench_NoMemory;
   else if (!FTTransfer(DMA_READ, 0xa000, Roms, 0x2000) || !FTTransfer(DMA_READ, 0xe000, Roms + 0x2000, 0x2000))
      Status = FTSt_DMAFailed;
   else
   {
      Out.BasicSum = FTBenchSum(Roms, 0x2000);
      Out.KernalSum = FTBenchSum(Roms + 0x2000, 0x2000);
      FTBenchIrq(&Out);
      bool Hooks = Run & 1 || Run == 4;
      FTLiveFailed = 0;
      // IRQ, % above is what isrPHI2 takes while it runs. The runs that send nothing to the
      // C64 mask it, as TeensyCPU's slices do, so they time the emulator alone; the live
      // run's writes need it for their DMA.
      if (Run == 4) FTBenchItcm::FTBenchRun(Roms, Hooks, FTLiveWrite, &Out);
      else
      {
         FTPhi2(false);
         if (Run >= 2) FTBenchItcm::FTBenchRun(Roms, Hooks, NULL, &Out);
         if (Run == 2) FTMicro(Roms);
         else FTBenchFlash::FTBenchRun(Roms, Hooks, NULL, &Out);
         FTPhi2(true);
      }
      Out.LiveFailed = FTLiveFailed;
   }
   free(Roms);
   if (Status == FTSt_Done && !FTTransfer(DMA_WRITE, FTBenchResults + 32 * Run, (uint8_t *)&Out, sizeof Out))
      Status = FTSt_DMAFailed;
   return Status;
}

static FLASHMEM uint8_t FTRunRoutine(uint32_t *ComputeCyc)
{
   uint8_t Routine = FTRegs[FTReg_Routine - FTReg_First];
   if (Routine >= FTBenchRoutine && Routine < FTBenchRoutine + 4) return FTEmuBench(Routine - FTBenchRoutine);
   if (Routine == FTBenchLive) return FTEmuBench(4);
   if (Routine >= FTRaceRoutine && Routine < FTRaceRoutine + FTRace_Modes) return FTRace(Routine - FTRaceRoutine);
   if (Routine > FTHoldSweep) return FTHold(Routine - FTHoldSweep, 2);
   if (Routine > FTHoldFixed) return FTHold(Routine - FTHoldFixed, 1);
   if (Routine > FTHoldCycle && Routine < FTHoldFixed) return FTHoldCycled(Routine - FTHoldCycle);
   if (Routine > FTHoldRoutine && Routine < FTHoldRoutine + 64) return FTHold(Routine - FTHoldRoutine, 0);
   if (Routine >= sizeof FTRoutines / sizeof FTRoutines[0]) return FTSt_BadCommand;

   CbmCpu Cpu;
   uint8_t Before[256];
   memset(&Cpu, 0, sizeof Cpu);
   for (int i = 0; i < 2; i++)
      if (!FTTransfer(DMA_READ, FTSpanFirst[i], &Cpu.Zp[FTSpanFirst[i]], FTSpanLen[i])) return FTSt_DMAFailed;
   memcpy(Before, Cpu.Zp, sizeof Before);

   // The caller leaves A = $61 with N/Z from it, as at the ROM entries
   Cpu.A = Cpu.Zp[0x61];
   Cpu.P = (Cpu.A ? 0 : CBM_FLAG_Z) | (Cpu.A & CBM_FLAG_N);

   uint32_t Start = ARM_DWT_CYCCNT;
   CbmFloatResult Result = FTRoutines[Routine](&Cpu);
   *ComputeCyc = ARM_DWT_CYCCNT - Start;
   if (Result != CbmFloat_Done) return FTSt_Native;

   for (int i = 0; i < 2; i++)
      if (memcmp(&Cpu.Zp[FTSpanFirst[i]], &Before[FTSpanFirst[i]], FTSpanLen[i]) &&
          !FTTransfer(DMA_WRITE, FTSpanFirst[i], &Cpu.Zp[FTSpanFirst[i]], FTSpanLen[i])) return FTSt_DMAFailed;

   uint8_t *Out = (uint8_t *)&FTRegs[FTReg_A - FTReg_First];
   Out[0] = Cpu.A; Out[1] = Cpu.X; Out[2] = Cpu.Y; Out[3] = Cpu.P;
   Out[4] = Cpu.Set; Out[5] = Cpu.Set >> 8;
   return FTSt_Done;
}
#endif

static FLASHMEM void FTService()
{
   uint8_t Command = FTPending;
   bool Held = Command == FTCmd_PingHalt || Command == FTCmd_Routine;
#ifdef Fab04_FullDMACapable
   if (Held && DMA_State != DMA_S_ActiveReady) return;  //not stopped yet: the next loop()
#endif
   uint32_t TakenUp = ARM_DWT_CYCCNT;
   FTPending = 0;
   uint32_t ComputeCyc = 0;
   uint8_t Status = FTSt_Done;
#ifdef Fab04_FullDMACapable
   if (Command == FTCmd_Routine) Status = FTRunRoutine(&ComputeCyc);
#else
   if (Held) Status = FTSt_NoDMA;
#endif
   if (!Held && Command != FTCmd_PingPoll) Status = FTSt_BadCommand;
   FTPut16(FTReg_LatencyLo, TakenUp - FTCommandCyc);
   FTPut16(FTReg_ComputeLo, ComputeCyc);
   FTPut16(FTReg_WorkLo, ARM_DWT_CYCCNT - TakenUp);
   FTRegs[FTReg_Command - FTReg_First] = Status;
#ifdef Fab04_FullDMACapable
   if (Held) CloseDMA();
#endif
}

void IO1Hndlr_Debug(uint8_t Address, bool R_Wn)
{
   #ifndef DbgIOTraceLog
      BigBuf[BigBufCount] = Address; //initialize w/ address
   #endif
   if (R_Wn) //High (IO1 Read)
   {
      if (Address >= FTReg_First) DataPortWriteWaitLog(FTRegs[Address - FTReg_First]);
   }
   else  // IO1 write
   {
      uint8_t Data = DataPortWaitRead();
      BigBuf[BigBufCount] |= (Data<<8) | IOTLDataValid;
      if (Address == FTReg_Command)
      {
         FTCommandCyc = ARM_DWT_CYCCNT;
         FTRegs[FTReg_Command - FTReg_First] = FTSt_Busy;
         FTPending = Data;
#ifdef Fab04_FullDMACapable
         if (Data == FTCmd_PingHalt || Data == FTCmd_Routine) DMA_State = DMA_S_StartImmediate;
#endif
      }
      else if (Address >= FTReg_Routine && Address <= FTReg_DriveLo + 1) FTRegs[Address - FTReg_First] = Data;
   }
   #ifndef DbgIOTraceLog
      if (R_Wn) BigBuf[BigBufCount] |= IOTLRead;
      if (BigBufCount < BigBufSize-1) BigBufCount++;
   #endif
}

FLASHMEM void PollingHndlr_Debug()
{
   usbHostMIDI.read();
   usbDevMIDI.read();
   if (FTPending) FTService();
}

