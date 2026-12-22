// SPDX-License-Identifier: MIT
#pragma once

// The light pen's bus job (IOH_LightPen.c has the why), written against a Bus so the host harness
//  (tests/light_pen_harness.cpp) can run it on a simulated C64.  Bus has two calls; Idle() spends
//  one PHI2 cycle driving nothing, and
//
//     bool Cycle(uint16_t Address, bool Read, uint8_t &Data)
//
//  which spends exactly one PHI2 cycle, and returns false, having driven nothing, in a cycle the
//  bus can't be used (BA low, or settling after it).

#include "LightPenMath.h"

enum : uint8_t
{
   LightPen_StatPenDown = 0x01,
   LightPen_StatSkipped = 0x02,   // the last strike was skipped: CIA1's DDRB was not $00
   LightPen_StatNoSync  = 0x04,   // the last job never saw $D012 change on two reads in a row
};

struct LightPenJobResult
{
   bool     Struck;
   uint16_t Line;        // the line struck
   uint8_t  D;           // the cycle struck, counted from that line's sync cycle
   uint32_t Countdown;   // PHI2 cycles to count off the bus before the next job, 0 for none
   uint8_t  Status;      // LightPen_StatSkipped / LightPen_StatNoSync, or 0 after a strike
   uint8_t  HiByte;      // what the first read of $D011 returned, for diagnosis
   uint8_t  DDRB;        // what the read of CIA1's DDRB returned ($FF if never read)
   uint16_t SyncLine;    // the last line synced on (0 if none)
   uint16_t Reads;       // bus cycles the job used
   uint16_t Early;       // lines from the first sync to the pen's line: how early the start came
   bool     Missed;      // the sync came after the pen's line, or too early to wait on: no strike this frame
   bool     SyncLate;    // the job had the bus before the pen's line but synced after it (sprite
                         //  fetches across every line start): a longer lead, as for a late start
};

// Aim (LightPen_PackAim) and Down are read again after the strike, for where to be a frame later:
//  thread mode may have moved the pen while the job ran.  Late puts the strike a cycle after the
//  aim's base cycle, for dithering.
//  LeadLines is how many lines before the pen's line the bus is asked for: the job waits on the
//  bus from a start up to LeadLines + 1 lines early, and leaves the bus when it is earlier than that.
//  Bus also has Idle(): one cycle that drives nothing.
template<class Bus>
static inline LightPenJobResult LightPen_RunJob(Bus &B, const LightPenGeom &G, const volatile uint32_t &Aim,
                                               const volatile bool &Down, bool Late = false,
                                               uint16_t LeadLines = LightPen_StartLeadLines)
{
   LightPenJobResult R = { false, 0, 0, 0, 0, 0, 0xFF, 0, 0, 0, false, false };
   const uint16_t WaitLines = LeadLines + 1;
   const uint32_t MaxCycles = (uint32_t)G.CyclesPerLine * (WaitLines + LightPen_SyncLines);
   uint32_t Cycles = 0;
   uint8_t Byte = 0, Prev = 0;
   bool PrevRead = false, Hi = false;

   // bit 8 of the line, once; LightPen_FullLine follows it from there
   while (!B.Cycle(LightPen_HiBitAddr, true, Byte))
      if (++Cycles > MaxCycles) { R.Status = LightPen_StatNoSync; return R; }
   Hi = Byte & 0x80;
   R.HiByte = Byte;

   const uint32_t AimNow = Aim;
   const uint16_t AimLine = LightPen_AimLine(AimNow);
   uint8_t StrikeD = LightPen_AimD(AimNow) + (Late ? 1 : 0);
   if (StrikeD > G.CyclesPerLine - LightPen_LastDGap) StrikeD = G.CyclesPerLine - LightPen_LastDGap;

   // sync, once: the cycle in which $D012 first reads a new line, seen on two reads in a row.  From
   //  there the job counts cycles, one per Bus call, to the strike: it holds the bus throughout, so
   //  the count is exact across bad lines and sprite fetches, which only cost a sync its two reads.
   uint16_t Line;
   for (;;)
   {
      if (++Cycles > MaxCycles) { R.Status = LightPen_StatNoSync; return R; }
      if (!B.Cycle(LightPen_SyncAddr, true, Byte)) { PrevRead = false; continue; }
      const bool Changed = PrevRead && Byte != Prev;
      const uint8_t Was = Prev;
      Prev = Byte;
      PrevRead = true;
      if (!Changed) continue;
      Line = LightPen_FullLine(Byte, Was, Hi);
      if (Line != 0) break;  // line 0 changes a cycle late
   }
   R.SyncLine = Line;

   const uint16_t Ahead = LightPen_LinesAhead(G, Line, AimLine);
   R.Early = Ahead;
   R.Missed = Ahead > WaitLines;
   // past the pen's line already: was the job on the bus before it?  The sync took Cycles
   R.SyncLate = R.Missed && Cycles >= (uint32_t)(G.LinesPerFrame - Ahead) * G.CyclesPerLine;
   if (Ahead > WaitLines)
   {  // too early to wait on the bus, or the start came after the pen's line: count it off the bus
      R.Countdown = LightPen_Countdown(G, Line, 1, AimLine, false, LeadLines);
      if (R.Countdown) return R;
   }

   // Cycles from the sync cycle (0) to the strike; the strike moves a line down, once, if the VIC
   //  holds the bus then (a bad line), and lands up to LightPen_MaxSlip cycles late for a sprite fetch
   uint32_t N = 0;
   uint32_t Strike = (uint32_t)Ahead * G.CyclesPerLine + StrikeD;
   uint16_t StrikeLine = AimLine;
   bool Moved = false;
   uint8_t DDRB = 0xFF;
   bool HaveDDRB = false, LatchClear = false;
   for (;;)
   {
      ++N;
      if (!HaveDDRB) { HaveDDRB = B.Cycle(LightPen_CIA1DDRB, true, DDRB); continue; }
      if (DDRB != 0x00)
      {  // a program is driving port B: leave it alone, and look again next frame
         R.DDRB = DDRB;
         R.Status = LightPen_StatSkipped;
         R.Countdown = Down ? LightPen_Countdown(G, Line, N, LightPen_AimLine(Aim), true, LeadLines) : 0;
         return R;
      }
      if (!LatchClear) { uint8_t Zero = 0x00; LatchClear = B.Cycle(LightPen_CIA1PRB, false, Zero); continue; }
      if (N < Strike) { B.Idle(); continue; }
      if (N <= Strike + LightPen_MaxSlip)
      {
         uint8_t Out = LightPen_PB4;
         if (B.Cycle(LightPen_CIA1DDRB, false, Out)) break;
         continue;
      }
      if (Moved || StrikeLine + 1 >= G.LinesPerFrame - 1)
      {  // held off twice: no strike this frame
         R.DDRB = DDRB;
         R.Countdown = Down ? LightPen_Countdown(G, Line, N, LightPen_AimLine(Aim), true, LeadLines) : 0;
         return R;
      }
      Moved = true;
      StrikeLine++;
      Strike += G.CyclesPerLine;
      B.Idle();
   }
   R.Struck = true;
   R.DDRB = DDRB;
   R.Line = StrikeLine;
   // lines from the sync to the strike, counted forward so a sync late in the last frame wraps
   const uint32_t LinesToStrike = (uint32_t)Ahead + (Moved ? 1 : 0);
   R.D = (uint8_t)(N - LinesToStrike * G.CyclesPerLine);

   // put the port back: DDRB to $00 lets PB4 rise again (the VIC only acts on the fall)
   uint8_t Restore = 0x00;
   do N++; while (!B.Cycle(LightPen_CIA1DDRB, false, Restore));

   const uint32_t SinceStrikeLine = N - LinesToStrike * G.CyclesPerLine;
   R.Countdown = Down ? LightPen_Countdown(G, StrikeLine, SinceStrikeLine, LightPen_AimLine(Aim), true, LeadLines) : 0;
   return R;
}
