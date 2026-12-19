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
//                     [ddrb V] [seed N] [move]
//
// prints one line per frame: "frame F latch X Y" or "frame F none", then a summary:
//   "aim X LINE" "struck N" "nosync N" "skipped N" "maxhold CYCLES" "ddrb V prb V"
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
         if (D + 1 >= (uint32_t)G.CyclesPerLine) L = (L + 1) % G.LinesPerFrame;
         if (L != (uint32_t)G.LinesPerFrame - 1)
         {
            Latched = true;
            LatchX = LightPen_LatchX(G, (uint8_t)D);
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
                     (LightPen_LatchX(G, LightPen_AimD(LatchAim)) + LightPen_AimFrac(LatchAim)) % G.XWrap,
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
      if (!Used && S.BALow()) Settle = 3;
      Held++;
      S.Tick();
      return Used;
   }
};

int main(int argc, char **argv)
{
   if (argc < 5) { fprintf(stderr, "usage\n"); return 2; }
   Sim S;
   S.G = !strcmp(argv[1], "ntsc") ? LightPen_NTSC : LightPen_PAL;
   const int X = atoi(argv[2]), Y = atoi(argv[3]), Frames = atoi(argv[4]);
   bool Move = false, Dither = false;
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

   int Struck = 0, NoSync = 0, Skipped = 0;
   uint8_t Carry = 0;
   uint32_t MaxHold = 0;
   S.Aim = &Aim;
   S.FramesWanted = Frames;
   S.FrameNo = 0;
   while (S.FrameNo < Frames)
   {
      SimBus B(S);
      const uint8_t Frac = LightPen_AimFrac(Aim);
      const LightPenJobResult R = LightPen_RunJob(B, S.G, Aim, Down, LightPen_DitherUp(Carry, Frac));
      if (B.Held > MaxHold) MaxHold = B.Held;
      if (R.Struck) { Struck++; Carry = LightPen_DitherCarry(Carry, Frac); }
      if (R.Status & LightPen_StatNoSync) NoSync++;
      if (R.Status & LightPen_StatSkipped) Skipped++;

      // off the bus: the release cycle, the countdown, the stale ISR entry, then the safe start's wait
      uint32_t Wait = R.Countdown ? R.Countdown : 20000;  // a lost job: the thread retries ~20 mS later
      Wait += 1 + S.Rand(2) + 1 + S.Rand(4);
      while (Wait-- && S.FrameNo < Frames)
      {
         S.Tick();
         if (S.FrameEnded && Move)
            SetAim(LightPen_MinX(S.G) + (S.FrameNo * 7) % (LightPen_MaxX(S.G) - LightPen_MinX(S.G) + 1),
                   20 + (S.FrameNo * 37) % (S.G.LinesPerFrame - 40));
         S.FrameEnded = false;
      }
   }
   printf("aim %d %d\n", (LightPen_LatchX(S.G, LightPen_AimD(Aim)) + LightPen_AimFrac(Aim)) % S.G.XWrap,
          (int)LightPen_AimLine(Aim));
   printf("struck %d\nnosync %d\nskipped %d\nmaxhold %u\nddrb %02x prb %02x\n", Struck, NoSync, Skipped, MaxHold,
          S.DDRB, S.PRB);
   return 0;
}
