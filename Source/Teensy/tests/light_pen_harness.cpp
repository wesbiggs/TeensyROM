// SPDX-License-Identifier: MIT
// light_pen_harness: IOH_LightPen's bus job (LightPenJob.h) on a simulated C64 bus, frame after
// frame, as the firmware schedules it: a job runs, releases the bus with a countdown, the
// countdown is counted off one PHI2 cycle at a time, the next job starts a few cycles after it
// expires (the safe DMA start waits for a CPU read), and so on.
//
// The simulated VIC follows what VICE x64sc measures (LightPenMath.h): $D012 reads the new line
// from the line's first cycle (one cycle later on line 0), BA is low in cycles 11-53 of a bad
// line (from the sync cycle), and a fall on PB4 in cycle D latches (4*D - 46) mod W and the line,
// once a frame.  The CIA1 PB4 pin falls when DDRB bit 4 is 1 and PRB bit 4 is 0.
//
//   light_pen_harness ntsc|pal X LINE FRAMES [den] [yscroll N] [sprite LINE0 LINES FROM TO]
//                     [ddrb V] [seed N] [move] [dither] [quickstart] [irq LINE]
//                     [button] [up] [release F]
//
// button asks every job to press the pen's button (port 1 left, PB2) as it strikes, up the up line
//  (PB0) instead, release F to let go from frame F; the summary's ddrb then shows what the jobs left.
//
//   light_pen_harness setbutton DDRB PRB WANT OURS [balow N]: the pen-up button job alone, on a port
//  that reads DDRB and PRB, with BA low for the first N cycles.  Prints "left V ddrb V prb V".
//
// The DMA start is the light pen handler's safe one: it asserts only at a read where BA is low, or
// at the read after a CPU write (an interrupt's pushes, on line LINE with irq).  It never asserts
// after a run of reads alone, as the firmware's own safe start does after 5000: the next cycle
// could be a write, which the CPU makes even with /DMA held, and loses.  So a read-only loop with
// the screen off and no interrupt never starts: the handler gives up after 100 mS (stuck) and asks
// again 20 mS later.  quickstart asserts within 1-5 cycles.
//
// prints one line per frame: "frame F latch X Y" or "frame F none", then a summary:
//   "aim X LINE" "struck N" "nosync N" "skipped N" "stuck N" "maxhold CYCLES" "ddrb V prb V"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../MinimalBoot/Common/IO_Handlers/LightPenJob.h"

struct Sim
{
   LightPenGeom G;
   uint64_t T = 0;                  // PHI2 cycles since a frame's line 0, cycle 0
   bool DEN = false;
   uint8_t YScroll = 3;
   int SprLine0 = -1, SprLines = 0, SprFrom = 0, SprTo = 0;
   uint8_t DDRB = 0, PRB = 0x5a;    // PRB starts nonzero: the job has to clear it before PB4 can drive low
   bool LPLow = false, Latched = false;
   int LatchX = -1, LatchY = -1;
   uint32_t Rng = 1;
   const volatile uint32_t *Aim = nullptr;
   uint32_t LatchAim = 0;           // the aim in force when the latch fell (LightPen_PackAim)
   int FrameNo = 0, FramesWanted = 0;

   uint32_t Line() const { return (uint32_t)((T / G.CyclesPerLine) % G.LinesPerFrame); }
   uint32_t Cyc() const { return (uint32_t)(T % G.CyclesPerLine); }
   uint64_t Frame() const { return T / ((uint64_t)G.CyclesPerLine * G.LinesPerFrame); }

   bool BALow() const
   {
      const uint32_t L = Line(), C = Cyc();
      if (DEN && L >= 0x30 && L <= 0xF7 && (L & 7) == YScroll && C >= 11 && C <= 53) return true;
      if (SprLine0 >= 0 && (int)L >= SprLine0 && (int)L < SprLine0 + SprLines && (int)C >= SprFrom && (int)C <= SprTo)
         return true;
      return false;
   }

   uint8_t ReadD012() const
   {
      uint32_t L = Line();
      if (L == 0 && Cyc() == 0) L = G.LinesPerFrame - 1;  // line 0's $D012 changes a cycle late
      return (uint8_t)L;
   }
   uint8_t ReadD011() const { return (uint8_t)((Line() & 0x100) ? 0x80 : 0) | (DEN ? 0x10 : 0) | YScroll; }

   void Pins()
   {
      const bool Low = (DDRB & 0x10) && !(PRB & 0x10);
      if (Low && !LPLow && !Latched)
      {
         const uint32_t D = Cyc();
         uint32_t L = Line();
         if (D + LightPen_StrikeLate + 1 >= (uint32_t)G.CyclesPerLine) L = (L + 1) % G.LinesPerFrame;
         if (L != (uint32_t)G.LinesPerFrame - 1)
         {
            Latched = true;
            LatchX = LightPen_StrikeX(G, (uint8_t)D);  // the TR+'s DMA strike lands a cycle late
            LatchY = (uint8_t)L;
            LatchAim = *Aim;
         }
      }
      LPLow = Low;
   }

   // advance one cycle; at a frame start the latch re-arms
   void Tick()
   {
      const uint64_t F = Frame();
      T++;
      if (Frame() == F) return;
      if (FrameNo < FramesWanted)
      {
         if (LatchX < 0) printf("frame %d none\n", FrameNo);
         else printf("frame %d latch %d %d aim %d %d\n", FrameNo, LatchX, LatchY,
                     (LightPen_StrikeX(G, LightPen_AimD(LatchAim)) + LightPen_AimFrac(LatchAim)) % G.XWrap,
                     LightPen_AimLine(LatchAim) & 0xFF);
      }
      FrameNo++;
      LatchX = LatchY = -1;
      LatchAim = 0;
      Latched = false;
      FrameEnded = true;
   }
   bool FrameEnded = false;

   uint32_t Rand(uint32_t N) { Rng = Rng * 1103515245u + 12345u; return (Rng >> 16) % N; }
};

// The bus as the job sees it: Settle as LightPenDMABus has it
struct SimBus
{
   Sim &S;
   uint8_t Settle = 3;
   uint32_t Held = 0;
   SimBus(Sim &s) : S(s) {}
   bool Cycle(uint16_t Addr, bool Read, uint8_t &Data)
   {
      bool Used = false;
      if (Settle) Settle--;
      else if (!S.BALow())
      {
         Used = true;
         if (Read)
         {
            if (Addr == 0xD012) Data = S.ReadD012();
            else if (Addr == 0xD011) Data = S.ReadD011();
            else if (Addr == 0xDC03) Data = S.DDRB;
            else Data = 0xFF;
         }
         else
         {
            if (Addr == 0xDC03) S.DDRB = Data;
            else if (Addr == 0xDC01) S.PRB = Data;
            else { fprintf(stderr, "unexpected write $%04x\n", Addr); exit(2); }
            S.Pins();
         }
      }
      if (!Used && S.BALow()) Settle = LightPen_SettleAfterBA;
      Held++;
      S.Tick();
      return Used;
   }
   void Idle()
   {
      if (S.BALow()) Settle = LightPen_SettleAfterBA;
      else if (Settle) Settle--;
      Held++;
      S.Tick();
   }
};

// light_pen_harness touch ntsc|pal PMINX PMAXX PMINY PMAXY [cal RX0 RY0 RX1 RY1] [saved] [RAWX RAWY]...:
//  a touch panel with those logical ranges.  Prints the two calibration targets, "target N X Y",
//  "usable 0|1" for the calibration, then for each raw position "default X Y" (the panel's range
//  standing for the frame) and "calibrated X Y".  The calibration's touches landed at RX0,RY0 and
//  RX1,RY1, or where the default mapping puts the targets, one panel unit off on each axis.  With
//  "saved", the calibration goes through the 4 bytes it is saved in first ("saved B0 B1 B2 B3").
static int TouchMain(int argc, char **argv)
{
   const LightPenGeom G = !strcmp(argv[2], "ntsc") ? LightPen_NTSC : LightPen_PAL;
   const int32_t MinX = atoi(argv[3]), MaxX = atoi(argv[4]), MinY = atoi(argv[5]), MaxY = atoi(argv[6]);
   const LightPenTouchCal Def = LightPen_TouchDefault(G, MinX, MaxX, MinY, MaxY);
   // where a touch on each target lands on the panel: invert the default mapping
   LightPenTouchCal Cal;
   for (uint8_t N = 0; N < 2; N++)
   {
      int16_t TX, TY;
      LightPen_TouchTarget(G, N, TX, TY);
      printf("target %u %d %d\n", N, TX, TY);
      const int16_t PX[2] = { Def.PenX[0], Def.PenX[1] }, PY[2] = { Def.PenY[0], Def.PenY[1] };
      const int32_t RX[2] = { Def.RawX[0], Def.RawX[1] }, RY[2] = { Def.RawY[0], Def.RawY[1] };
      // raw = R0 + (pen - P0) * (R1 - R0) / (P1 - P0), the default mapping backwards
      Cal.RawX[N] = RX[0] + (int32_t)((int64_t)(TX - PX[0]) * (RX[1] - RX[0]) / (PX[1] - PX[0])) + 1;
      Cal.RawY[N] = RY[0] + (int32_t)((int64_t)(TY - PY[0]) * (RY[1] - RY[0]) / (PY[1] - PY[0])) + 1;
      Cal.PenX[N] = TX;
      Cal.PenY[N] = TY;
   }
   int First = 7;
   if (argc >= 12 && !strcmp(argv[7], "cal"))
   {  // the touches on the two targets landed here instead
      Cal.RawX[0] = atoi(argv[8]);  Cal.RawY[0] = atoi(argv[9]);
      Cal.RawX[1] = atoi(argv[10]); Cal.RawY[1] = atoi(argv[11]);
      First = 12;
   }
   bool Usable = LightPen_TouchCalUsable(Cal);
   if (First < argc && !strcmp(argv[First], "saved"))
   {
      uint8_t B[4];
      LightPen_TouchCalToBytes(Cal, MinX, MaxX, MinY, MaxY, B);
      printf("saved %u %u %u %u\n", B[0], B[1], B[2], B[3]);
      Usable = LightPen_TouchCalFromBytes(G, B, MinX, MaxX, MinY, MaxY, Cal);
      First++;
   }
   printf("usable %d\n", Usable ? 1 : 0);
   for (int i = First; i + 1 < argc; i += 2)
   {
      int32_t X, Y;
      LightPen_TouchToPen(Def, atoi(argv[i]), atoi(argv[i + 1]), X, Y);
      printf("default %ld %ld\n", (long)X, (long)Y);
      LightPen_TouchToPen(Cal, atoi(argv[i]), atoi(argv[i + 1]), X, Y);
      printf("calibrated %ld %ld\n", (long)X, (long)Y);
   }
   return 0;
}

// The pen-up button job on a bare port: no VIC, BA low for the first BALow cycles
struct PortBus
{
   uint8_t DDRB, PRB;
   int BALow = 0;
   bool Cycle(uint16_t Addr, bool Read, uint8_t &Data)
   {
      if (BALow > 0) { BALow--; return false; }
      if (Read) Data = Addr == 0xDC03 ? DDRB : 0xFF;
      else if (Addr == 0xDC03) DDRB = Data;
      else if (Addr == 0xDC01) PRB = Data;
      else { fprintf(stderr, "unexpected write $%04x\n", Addr); exit(2); }
      return true;
   }
};

static int SetButtonMain(int argc, char **argv)
{
   PortBus P;
   P.DDRB = (uint8_t)strtol(argv[2], NULL, 0);
   P.PRB = (uint8_t)strtol(argv[3], NULL, 0);
   const uint8_t Want = (uint8_t)strtol(argv[4], NULL, 0), Ours = (uint8_t)strtol(argv[5], NULL, 0);
   if (argc >= 8 && !strcmp(argv[6], "balow")) P.BALow = atoi(argv[7]);
   uint8_t Seen;
   const uint8_t Left = LightPen_SetButton(P, Want, Ours, Seen);
   printf("left %02x ddrb %02x prb %02x\n", Left, P.DDRB, P.PRB);
   return 0;
}

int main(int argc, char **argv)
{
   if (argc >= 7 && !strcmp(argv[1], "touch")) return TouchMain(argc, argv);
   if (argc >= 6 && !strcmp(argv[1], "setbutton")) return SetButtonMain(argc, argv);
   if (argc < 5) { fprintf(stderr, "usage\n"); return 2; }
   Sim S;
   S.G = !strcmp(argv[1], "ntsc") ? LightPen_NTSC : LightPen_PAL;
   const int X = atoi(argv[2]), Y = atoi(argv[3]), Frames = atoi(argv[4]);
   bool Move = false, Dither = false, QuickStart = false;
   int IrqLine = -1, ReleaseFrame = -1;
   uint8_t Button = 0, Ours = 0;
   for (int i = 5; i < argc; i++)
   {
      if (!strcmp(argv[i], "den")) S.DEN = true;
      else if (!strcmp(argv[i], "yscroll")) S.YScroll = atoi(argv[++i]);
      else if (!strcmp(argv[i], "sprite"))
      {
         S.SprLine0 = atoi(argv[++i]); S.SprLines = atoi(argv[++i]);
         S.SprFrom = atoi(argv[++i]); S.SprTo = atoi(argv[++i]);
      }
      else if (!strcmp(argv[i], "ddrb")) S.DDRB = (uint8_t)strtol(argv[++i], NULL, 0);
      else if (!strcmp(argv[i], "seed")) S.Rng = atoi(argv[++i]);
      else if (!strcmp(argv[i], "move")) Move = true;
      else if (!strcmp(argv[i], "dither")) Dither = true;
      else if (!strcmp(argv[i], "quickstart")) QuickStart = true;
      else if (!strcmp(argv[i], "irq")) IrqLine = atoi(argv[++i]);
      else if (!strcmp(argv[i], "button")) Button = LightPen_PB2;
      else if (!strcmp(argv[i], "up")) Button = LightPen_PB0;
      else if (!strcmp(argv[i], "release")) ReleaseFrame = atoi(argv[++i]);
   }

   // the aim, as LightPen_SetPen makes it
   volatile uint32_t Aim;
   volatile bool Down = true;
   auto SetAim = [&](int AX, int AY)
   {
      if (AX < LightPen_MinX(S.G)) AX = LightPen_MinX(S.G);
      if (AX > LightPen_MaxX(S.G)) AX = LightPen_MaxX(S.G);
      uint8_t D, Frac = 0;
      if (Dither) D = LightPen_BaseD(S.G, (int16_t)AX, Frac);
      else D = LightPen_StrikeD(S.G, (int16_t)AX);
      Aim = LightPen_PackAim(LightPen_ClampLine(S.G, AY), D, Frac);
   };
   SetAim(X, Y);

   // start somewhere in the first frame, as the thread's first job would
   for (uint32_t n = S.Rand((uint32_t)S.G.CyclesPerLine * S.G.LinesPerFrame); n; n--) S.Tick();
   S.FrameEnded = false;
   S.Latched = false;
   S.LatchX = S.LatchY = -1;

   int Struck = 0, NoSync = 0, Skipped = 0, Stuck = 0;
   const uint32_t StuckCycles = 100000;  // the handler's 100 mS, at ~1 MHz
   uint8_t Carry = 0;
   LightPenLeads Leads;
   bool Counted = false;
   const int SettleFrames = 20;     // the lead adapts over the first frames
   uint64_t HeldSettled = 0;
   uint32_t MaxHoldSettled = 0;
   uint32_t MaxHold = 0;
   S.Aim = &Aim;
   S.FramesWanted = Frames;
   S.FrameNo = 0;
   uint32_t StartWaited = 0;   // cycles the last start waited, for LightPen_StartLate
   while (S.FrameNo < Frames)
   {
      SimBus B(S);
      const uint8_t Frac = LightPen_AimFrac(Aim);
      LightPenLead &Lead = LightPen_LeadFor(Leads, LightPen_AimLine(Aim));
      const uint8_t RanD = LightPen_AimD(Aim);
      const uint16_t RanLead = Lead.Lines;
      if (ReleaseFrame >= 0 && S.FrameNo >= ReleaseFrame) Button = 0;
      const LightPenJobResult R = LightPen_RunJob(B, S.G, Aim, Down, LightPen_DitherUp(Carry, Frac), Lead.Lines,
                                                  Button, Ours);
      Ours = R.Button;
      if (Counted)
         LightPen_AdaptLead(Lead, (R.Status & LightPen_StatNoSync) || R.SyncLate ||
                                  LightPen_StartLate(S.G, StartWaited, RanLead, RanD),
                            R.Struck, LightPen_LeadRoom(S.G, StartWaited, R.Early));
      if (getenv("LPDEBUG"))
         fprintf(stderr, "f%d line%u job: struck %d line %u early %u missed %d status %x countdown %u held %u lead %u counted %d\n",
                 S.FrameNo, S.Line(), R.Struck, R.Line, R.Early, R.Missed, R.Status, R.Countdown, B.Held, Lead.Lines, Counted);
      if (B.Held > MaxHold) MaxHold = B.Held;
      if (S.FrameNo >= SettleFrames) { HeldSettled += B.Held; if (B.Held > MaxHoldSettled) MaxHoldSettled = B.Held; }
      if (R.Struck) { Struck++; Carry = LightPen_DitherCarry(Carry, Frac); }
      if (R.Status & LightPen_StatNoSync) NoSync++;
      if (R.Status & LightPen_StatSkipped) Skipped++;

      // off the bus: the release cycle, the countdown and the stale ISR entry; a lost job's next
      // start is the thread's, ~20 mS later
      const uint32_t Countdown = LightPen_Relead(S.G, R.Countdown, RanLead,
                                                 LightPen_LeadFor(Leads, LightPen_AimLine(Aim)).Lines);
      Counted = Countdown != 0;
      uint32_t Wait = (Counted ? Countdown : 20000) + 1 + S.Rand(2);
      auto Step = [&]()
      {
         S.Tick();
         if (S.FrameEnded && Move)
            SetAim(LightPen_MinX(S.G) + (S.FrameNo * 7) % (LightPen_MaxX(S.G) - LightPen_MinX(S.G) + 1),
                   20 + (S.FrameNo * 37) % (S.G.LinesPerFrame - 40));
         S.FrameEnded = false;
      };
      while (Wait-- && S.FrameNo < Frames) Step();
      // the safe start: a read with BA low, or the read after a CPU write; given up after 100 mS
      if (QuickStart) { StartWaited = 1 + S.Rand(5); for (uint32_t n = StartWaited; n; n--) Step(); }
      else for (;;)
      {
         uint32_t Waited = 0;
         while (S.FrameNo < Frames && !S.BALow() && !((int)S.Line() == IrqLine && S.Cyc() < 8) &&
                Waited < StuckCycles) { Step(); Waited++; }
         if (Waited < StuckCycles) { Step(); StartWaited = Waited + 1; break; }  // asserts in the next PHI2 low
         // given up: the thread asks again 20 mS later, as a first ask
         Stuck++;
         Counted = false;
         for (uint32_t n = 20000; n && S.FrameNo < Frames; n--) Step();
      }
      if (S.FrameNo >= Frames) break;
      Step();     // the ISR entry that runs the job
   }
   printf("aim %d %d\n", (LightPen_StrikeX(S.G, LightPen_AimD(Aim)) + LightPen_AimFrac(Aim)) % S.G.XWrap,
          (int)LightPen_AimLine(Aim));
   printf("stuck %d\n", Stuck);
   printf("struck %d\nnosync %d\nskipped %d\nmaxhold %u\nddrb %02x prb %02x\nlead %u\n", Struck, NoSync, Skipped,
          MaxHold, S.DDRB, S.PRB, LightPen_LeadFor(Leads, LightPen_AimLine(Aim)).Lines);
   // after the first SettleFrames frames: the most a job held the bus, and the mean per frame
   printf("settledhold %u %u\n", MaxHoldSettled,
          Frames > SettleFrames ? (unsigned)(HeldSettled / (Frames - SettleFrames)) : 0u);
   return 0;
}
