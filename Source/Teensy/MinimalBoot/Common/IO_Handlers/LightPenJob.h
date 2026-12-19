// SPDX-License-Identifier: MIT

// The light pen's bus job (IOH_LightPen.c has the why), written against a Bus so the host harness
//  (tests/light_pen_harness.cpp) can run it on a simulated C64.  Bus has one call:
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
};

// Aim (LightPen_PackAim) and Down are read again after the strike, for where to be a frame later:
//  thread mode may have moved the pen while the job ran.  Late puts the strike a cycle after the
//  aim's base cycle, for dithering.
template<class Bus>
static inline LightPenJobResult LightPen_RunJob(Bus &B, const LightPenGeom &G, const volatile uint32_t &Aim,
                                               const volatile bool &Down, bool Late = false)
{
   LightPenJobResult R = { false, 0, 0, 0, 0 };
   const uint32_t MaxCycles = (uint32_t)G.CyclesPerLine * LightPen_SyncLines;
   uint32_t Cycles = 0;
   uint8_t Byte = 0, Prev = 0;
   bool PrevRead = false, Hi = false;

   // bit 8 of the line, once; LightPen_FullLine follows it from there
   while (!B.Cycle(LightPen_HiBitAddr, true, Byte))
      if (++Cycles > MaxCycles) { R.Status = LightPen_StatNoSync; return R; }
   Hi = Byte & 0x80;

   const uint32_t AimNow = Aim;
   uint16_t StrikeLine = LightPen_AimLine(AimNow);
   uint8_t StrikeD = LightPen_AimD(AimNow) + (Late ? 1 : 0);
   if (StrikeD > G.CyclesPerLine - LightPen_LastDGap) StrikeD = G.CyclesPerLine - LightPen_LastDGap;
   bool Moved = false;  // the strike has already moved a line down

   for (;;)
   {
      // sync: the cycle in which $D012 first reads a new line, seen on two reads in a row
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

      const uint16_t Ahead = LightPen_LinesAhead(G, Line, StrikeLine);
      if (Ahead == 1) continue;  // the next line: wait for it on the bus
      if (Ahead != 0)
      {
         R.Countdown = LightPen_Countdown(G, Line, 1, StrikeLine, false);
         if (R.Countdown) return R;
         continue;
      }

      // the pen's line: CIA1's DDRB first, then PRB's latch to 0, then PB4 out in the strike cycle
      const uint8_t LastD = G.CyclesPerLine - LightPen_LastDGap;
      uint8_t D = 0;  // cycles since the sync cycle
      uint8_t DDRB = 0xFF;
      bool HaveDDRB = false, LatchClear = false;
      while (++D <= LastD && !R.Struck)
      {
         Cycles++;
         if (!HaveDDRB) HaveDDRB = B.Cycle(LightPen_CIA1DDRB, true, DDRB);
         else if (DDRB != 0x00) break;
         else if (!LatchClear) { uint8_t Zero = 0x00; LatchClear = B.Cycle(LightPen_CIA1PRB, false, Zero); }
         else if (D < StrikeD) B.Cycle(LightPen_CIA1DDRB, true, Byte);  // keeps the count; DDRB reads have no side effect
         else if (D > StrikeD + LightPen_MaxSlip) break;  // held off the strike cycle: a line down beats columns across
         else
         {
            uint8_t Out = LightPen_PB4;
            if (B.Cycle(LightPen_CIA1DDRB, false, Out)) { R.Struck = true; R.Line = Line; R.D = D; }
         }
      }

      if (HaveDDRB && DDRB != 0x00)
      {  // a program is driving port B: leave it alone, and look again next frame
         R.Status = LightPen_StatSkipped;
         R.Countdown = Down ? LightPen_Countdown(G, Line, D, LightPen_AimLine(Aim), true) : 0;
         return R;
      }
      if (!R.Struck)
      {  // a bad line (or sprite fetches) held the bus in the strike cycle: the next line takes it, once
         if (Moved || Line + 1 >= G.LinesPerFrame - 1)
         {
            R.Countdown = Down ? LightPen_Countdown(G, Line, D, LightPen_AimLine(Aim), true) : 0;
            return R;
         }
         Moved = true;
         StrikeLine = Line + 1;
         PrevRead = false;
         continue;
      }

      // put the port back: DDRB to $00 lets PB4 rise again (the VIC only acts on the fall)
      uint8_t Restore = 0x00;
      while (!B.Cycle(LightPen_CIA1DDRB, false, Restore)) D++;
      D++;

      R.Countdown = Down ? LightPen_Countdown(G, Line, D, LightPen_AimLine(Aim), true) : 0;
      return R;
   }
}
