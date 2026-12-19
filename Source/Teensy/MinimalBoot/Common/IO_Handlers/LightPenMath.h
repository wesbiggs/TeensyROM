// SPDX-License-Identifier: MIT

// Where in a frame the TR+ has to pull CIA1 PB4 low for the VIC-II to latch a given light pen
//  position, and when to take the bus to get there.  Plain arithmetic, so the host harness
//  (tests/light_pen_harness.cpp) runs the same code the firmware does.
//
// Times are counted from the sync cycle: the first PHI2 cycle in which a read of $D012 returns a
//  new raster line.  Measured in VICE x64sc (6569, 8565, 8562), that cycle is the first of the
//  line (cycle 1 in Christian Bauer's numbering), and a CIA1 write that pulls PB4 low D cycles
//  later latches
//
//     $D013 = (4*D - 46 - e) mod W        W = 252 on PAL (X wraps at $1F8), 256 on NTSC ($200)
//     $D014 = the line, low 8 bits        for D up to CyclesPerLine-2; the last cycle latches the next line
//
//  with e = 0 on a 6569 and 1 on an 8565 or 8562.  One cycle is 8 pixels, so the X steps are 4
//  units of $D013.  On a real machine the CIA's port timing may shift the whole table by a
//  cycle; LightPen_XTrim is there to correct it once a hardware run shows by how much.

#define LightPen_SyncAddr      0xD012
#define LightPen_HiBitAddr     0xD011
#define LightPen_CIA1PRB       0xDC01
#define LightPen_CIA1DDRB      0xDC03
#define LightPen_PB4           0x10

#define LightPen_FirstD        10    // earliest strike: the left border's edge, just before X wraps to 0 at D=12
#define LightPen_LastDGap      3
#define LightPen_SettleAfterBA 1     // cycles left alone after BA rises.  DMATransferISR leaves three, but the
                                     //  VIC hands the bus back with BA, and three cost a sync on every line
                                     //  where sprites 0-2 are fetched just before the line's first cycle
#define LightPen_MaxSlip       1     // cycles a strike may land late (8 pixels) before it moves a line down instead     // keep the strike this many cycles off the end of the line
#define LightPen_XOffset       46    // 4*D - 46 on a 6569
#define LightPen_LeadCycles    24    // and this many cycles more (the three-cycle skip, the release, margin)
#define LightPen_MinCountdown  8     // a shorter wait stays on the bus instead
#define LightPen_SyncLines     4     // give up a job that has not synced within this many lines past its wait
// The DMA start waits for a safe cycle (a CPU read after a write, or BA low) so as not to cut a
//  CPU write off, and in a read-only loop that can be lines away: a bad line, a sprite fetch or an
//  interrupt.  So a job asks for the bus LeadLines before the pen's line, waits there on the bus,
//  and the handler adapts LeadLines to how late the starts come (IOH_LightPen.c).
#define LightPen_MinLeadLines  2
#define LightPen_StartLeadLines 9    // a bad line comes every 8 lines across the text area
#define LightPen_MaxLeadLines  80    // the start's own fallback, 5000 reads, is about 80 lines

struct LightPenGeom
{
   uint8_t  CyclesPerLine;  // 63 PAL, 65 NTSC
   uint16_t LinesPerFrame;  // 312 PAL, 263 NTSC
   uint16_t XWrap;          // $D013 wraps at 252 on PAL, 256 on NTSC
};

static const LightPenGeom LightPen_PAL  = { 63, 312, 252 };
static const LightPenGeom LightPen_NTSC = { 65, 263, 256 };

#define LightPen_XTrim  0    // cycles to add to every strike, for a machine whose latch sits off VICE's

// The $D013 value a strike D cycles after the sync cycle latches (6569; one less on an 8565/8562)
static inline uint8_t LightPen_LatchX(const LightPenGeom &G, uint8_t D)
{
   int32_t X = 4 * (int32_t)D - LightPen_XOffset;
   while (X < 0) X += G.XWrap;
   return (uint8_t)(X % G.XWrap);
}

// Pen X runs unwrapped, in $D013 units: 4*D - 46, so the strip of left border before the X wrap
//  is negative (-6 latches $D013 = W-6) and the axis stays continuous for a mouse or touch panel.
static inline int16_t LightPen_MinX(const LightPenGeom &) { return 4 * LightPen_FirstD - LightPen_XOffset; }
static inline int16_t LightPen_MaxX(const LightPenGeom &G)
{
   return 4 * (G.CyclesPerLine - LightPen_LastDGap) - LightPen_XOffset;
}

// The strike cycle nearest a pen X (unwrapped), for when dithering is off
static inline uint8_t LightPen_StrikeD(const LightPenGeom &G, int16_t X)
{
   int32_t D = ((int32_t)X + LightPen_XOffset + 2) / 4 + LightPen_XTrim;
   if (D < LightPen_FirstD) D = LightPen_FirstD;
   if (D > G.CyclesPerLine - LightPen_LastDGap) D = G.CyclesPerLine - LightPen_LastDGap;
   return (uint8_t)D;
}

// Dithering, for 2-pixel X from 8-pixel strikes: the aim's base cycle D latches the step at or
//  below the aim, and Frac (0-3, in $D013 units of 2 pixels) is how far the aim lies above it.
//  Error diffusion picks D+1 in Frac frames of every 4, spread as evenly as they go, so an average
//  of any N reads lands within 8/N pixels of the aim, and of 4 or 8 reads exactly on it.
static inline uint8_t LightPen_BaseD(const LightPenGeom &G, int16_t X, uint8_t &Frac)
{
   int32_t Units = (int32_t)X + LightPen_XOffset + 4 * LightPen_XTrim;
   if (Units < 0) Units = 0;
   int32_t D = Units / 4;
   Frac = (uint8_t)(Units % 4);
   if (D < LightPen_FirstD) { D = LightPen_FirstD; Frac = 0; }
   if (D >= G.CyclesPerLine - LightPen_LastDGap) { D = G.CyclesPerLine - LightPen_LastDGap; Frac = 0; }
   return (uint8_t)D;
}

// Whether this frame's strike goes a cycle late, and the carry after a strike that landed
static inline bool LightPen_DitherUp(uint8_t Carry, uint8_t Frac) { return Carry + Frac >= 4; }
static inline uint8_t LightPen_DitherCarry(uint8_t Carry, uint8_t Frac) { return (uint8_t)((Carry + Frac) & 3); }

// The aim, packed for the job to read in one load: line << 16 | Frac << 8 | D
static inline uint32_t LightPen_PackAim(uint16_t Line, uint8_t D, uint8_t Frac)
{
   return ((uint32_t)Line << 16) | ((uint32_t)(Frac & 3) << 8) | D;
}
static inline uint16_t LightPen_AimLine(uint32_t Aim) { return (uint16_t)(Aim >> 16); }
static inline uint8_t LightPen_AimD(uint32_t Aim) { return (uint8_t)Aim; }
static inline uint8_t LightPen_AimFrac(uint32_t Aim) { return (uint8_t)((Aim >> 8) & 3); }

// Lines that latch: not line 0 (its $D012 changes a cycle later, so it can't be the sync line
//  for a strike on itself) and not the last (the VIC doesn't latch there)
static inline uint16_t LightPen_ClampLine(const LightPenGeom &G, int32_t Line)
{
   if (Line < 2) return 2;
   if (Line > G.LinesPerFrame - 2) return G.LinesPerFrame - 2;
   return (uint16_t)Line;
}

// Whole lines from line From to line To, 0 when they are the same
static inline uint16_t LightPen_LinesAhead(const LightPenGeom &G, uint16_t From, uint16_t To)
{
   return (uint16_t)((To + G.LinesPerFrame - From) % G.LinesPerFrame);
}

// After syncing on line From and spending Elapsed cycles since, how many PHI2 cycles to count
//  off the bus before asking for it again, to ask LeadLines lines (and LightPen_LeadCycles) before
//  line To starts.  0 means it is closer than that: stay on the bus.  NextFrame, after a strike or
//  a skip on line From, puts To in the next frame even where it lies later in this one.
static inline uint32_t LightPen_Countdown(const LightPenGeom &G, uint16_t From, uint32_t Elapsed, uint16_t To,
                                          bool NextFrame, uint16_t LeadLines)
{
   uint32_t Lines = LightPen_LinesAhead(G, From, To);
   if (NextFrame && To >= From) Lines += G.LinesPerFrame;  // not again in this frame: the VIC latches once
   const int32_t Wait = (int32_t)(Lines * G.CyclesPerLine) - (int32_t)Elapsed -
                        (int32_t)(LeadLines * G.CyclesPerLine) - LightPen_LeadCycles;
   return Wait < LightPen_MinCountdown ? 0 : (uint32_t)Wait;
}

// The lead: double it after a start that came after the pen's line, and remember that a lead that
//  short missed.  After a window of strikes that all came at least two lines early, shorten it by
//  a line, but not to a length that has missed in the last LightPen_ForgetStrikes strikes: starts
//  come at bad lines, sprite fetches or interrupts, so a lead just too short misses most frames.
#define LightPen_AdaptWindow   16
#define LightPen_ForgetStrikes 1024
struct LightPenLead
{
   uint16_t Lines = LightPen_StartLeadLines;
   uint16_t MinEarly = 0xFFFF;   // the fewest lines early in this window
   uint8_t  Window = 0;          // strikes in this window
   uint16_t Missed = 0;          // the longest lead that has missed lately, 0 for none
   uint16_t SinceMiss = 0;       // strikes since then
};

static inline void LightPen_AdaptLead(LightPenLead &L, bool Missed, bool Struck, uint16_t Early)
{
   if (Missed)
   {
      if (L.Lines > L.Missed) L.Missed = L.Lines;
      L.SinceMiss = 0;
      L.Lines = L.Lines * 2 > LightPen_MaxLeadLines ? LightPen_MaxLeadLines : L.Lines * 2;
      L.Window = 0;
      L.MinEarly = 0xFFFF;
      return;
   }
   if (!Struck) return;
   if (L.Missed && ++L.SinceMiss >= LightPen_ForgetStrikes) L.Missed = 0;
   if (Early < L.MinEarly) L.MinEarly = Early;
   if (++L.Window < LightPen_AdaptWindow) return;
   if (L.MinEarly > 1 && L.Lines > LightPen_MinLeadLines && L.Lines - 1 > L.Missed) L.Lines--;
   L.Window = 0;
   L.MinEarly = 0xFFFF;
}

// The full raster line from the low byte just read, given the previous low byte and the line's
//  bit 8 as last known: only 255 -> 0 crosses into 256; any other change to 0 is a new frame
static inline uint16_t LightPen_FullLine(uint8_t Low, uint8_t PrevLow, bool &Hi)
{
   if (Low == 0) Hi = (PrevLow == 0xFF);
   return (uint16_t)((Hi ? 0x100 : 0) | Low);
}
