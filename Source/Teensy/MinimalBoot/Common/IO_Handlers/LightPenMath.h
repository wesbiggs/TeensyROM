// SPDX-License-Identifier: MIT
#pragma once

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
//  units of $D013.  That table is for a CPU write.  On a C64 with a TR+, a strike by DMA in cycle D
//  latched as a CPU write in D+1 would (Dec 19, one machine): LightPen_StrikeLate.

#define LightPen_SyncAddr      0xD012
#define LightPen_HiBitAddr     0xD011
#define LightPen_CIA1PRB       0xDC01
#define LightPen_CIA1DDRB      0xDC03
#define LightPen_PB4           0x10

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
#define LightPen_MaxLeadLines  120   // PAL: from the last bad line (247) round to just before the first (48)

struct LightPenGeom
{
   uint8_t  CyclesPerLine;  // 63 PAL, 65 NTSC
   uint16_t LinesPerFrame;  // 312 PAL, 263 NTSC
   uint16_t XWrap;          // $D013 wraps at 252 on PAL, 256 on NTSC
};

static const LightPenGeom LightPen_PAL  = { 63, 312, 252 };
static const LightPenGeom LightPen_NTSC = { 65, 263, 256 };

#define LightPen_StrikeLate 1  // cycles a DMA strike's latch lands after a CPU write's in the same cycle
#define LightPen_FirstD  (10 - LightPen_StrikeLate)  // earliest strike: latches the left border's edge,
                                                     //  as a CPU write at 10 would, before X wraps at 12

// The $D013 value a strike D cycles after the sync cycle latches (6569; one less on an 8565/8562)
static inline uint8_t LightPen_LatchX(const LightPenGeom &G, uint8_t D)
{
   int32_t X = 4 * (int32_t)D - LightPen_XOffset;
   while (X < 0) X += G.XWrap;
   return (uint8_t)(X % G.XWrap);
}

// The $D013 value a DMA strike in cycle D latches
static inline uint8_t LightPen_StrikeX(const LightPenGeom &G, uint8_t D)
{
   return LightPen_LatchX(G, (uint8_t)(D + LightPen_StrikeLate));
}

// Pen X runs unwrapped, in $D013 units: 4*D - 46, so the strip of left border before the X wrap
//  is negative (-6 latches $D013 = W-6) and the axis stays continuous for a mouse or touch panel.
static inline int16_t LightPen_MinX(const LightPenGeom &)
{
   return 4 * (LightPen_FirstD + LightPen_StrikeLate) - LightPen_XOffset;
}
static inline int16_t LightPen_MaxX(const LightPenGeom &G)
{
   return 4 * (G.CyclesPerLine - LightPen_LastDGap + LightPen_StrikeLate) - LightPen_XOffset;
}

// The strike cycle nearest a pen X (unwrapped), for when dithering is off
static inline uint8_t LightPen_StrikeD(const LightPenGeom &G, int16_t X)
{
   int32_t D = ((int32_t)X + LightPen_XOffset + 2) / 4 - LightPen_StrikeLate;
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
   int32_t Units = (int32_t)X + LightPen_XOffset - 4 * LightPen_StrikeLate;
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

// The lead: double it after a start that came after the strike it was asked for (LightPen_StartLate,
//  not a start that came early), and remember that a lead that short missed.  After a window of
//  strikes that each had room, shorten it by a line, but not to a length that has missed in the
//  last LightPen_ForgetStrikes strikes.  Each band of 32 lines keeps its own lead: in the text area
//  a bad line every 8 lines gives a start, while an aim in the top border may have to reach back
//  to the frame before's last bad line, and a pen that moves between them would otherwise keep
//  the longest lead everywhere.
#define LightPen_AdaptWindow   16
#define LightPen_ForgetStrikes 1024
struct LightPenLead
{
   uint16_t Lines = LightPen_StartLeadLines;
   bool     Tight = false;       // a strike in this window had no room to shorten
   uint8_t  Window = 0;          // strikes in this window
   uint16_t Missed = 0;          // the longest lead that has missed lately, 0 for none
   uint16_t SinceMiss = 0;       // strikes since then
};

// Whether a strike leaves room to ask a line later: it started at least two lines before the pen's
//  line, and either at once (asking later starts it later) or two lines or more after asking (it
//  waited for a bad line, sprite fetch or interrupt, which asking a line later still comes before).
//  A start that waited under two lines was for an event that asking later would come after.
static inline bool LightPen_LeadRoom(const LightPenGeom &G, uint32_t Waited, uint16_t Early)
{
   if (Early < 2) return false;
   return Waited <= LightPen_LeadCycles + 8 || Waited >= 2u * G.CyclesPerLine + LightPen_LeadCycles;
}

#define LightPen_LeadBandShift 5
#define LightPen_LeadBands     10    // 312 lines in bands of 32
struct LightPenLeads
{
   LightPenLead Band[LightPen_LeadBands];
};

static inline LightPenLead &LightPen_LeadFor(LightPenLeads &L, uint16_t Line)
{
   uint16_t B = Line >> LightPen_LeadBandShift;
   return L.Band[B < LightPen_LeadBands ? B : LightPen_LeadBands - 1];
}

static inline void LightPen_AdaptLead(LightPenLead &L, bool Missed, bool Struck, bool Room)
{
   if (Missed)
   {
      if (L.Lines > L.Missed) L.Missed = L.Lines;
      L.SinceMiss = 0;
      L.Lines = L.Lines * 2 > LightPen_MaxLeadLines ? LightPen_MaxLeadLines : L.Lines * 2;
      L.Window = 0;
      L.Tight = false;
      return;
   }
   if (!Struck) return;
   if (L.Missed && ++L.SinceMiss >= LightPen_ForgetStrikes) L.Missed = 0;
   if (!Room) L.Tight = true;
   if (++L.Window < LightPen_AdaptWindow) return;
   if (!L.Tight && L.Lines > LightPen_MinLeadLines && L.Lines - 1 > L.Missed) L.Lines--;
   L.Window = 0;
   L.Tight = false;
}

// A job's countdown was worked out with the lead it ran with; after LightPen_AdaptLead the next
//  start should come with the new one, or a doubled lead only takes effect a frame later
static inline uint32_t LightPen_Relead(const LightPenGeom &G, uint32_t Countdown, uint16_t Was, uint16_t Now)
{
   if (Countdown == 0 || Was == Now) return Countdown;
   if (Now < Was) return Countdown + (uint32_t)(Was - Now) * G.CyclesPerLine;
   const uint32_t Sooner = (uint32_t)(Now - Was) * G.CyclesPerLine;
   return Countdown > Sooner + LightPen_MinCountdown ? Countdown - Sooner : LightPen_MinCountdown;
}

// Whether a counted start came after the strike it was asked for.  The countdown asks for the bus
//  LightPen_LeadCycles before the line LeadLines ahead of the pen's, so a start that waited past
//  that and the strike's cycle has lost a frame, even if it then lands early for the next one.
static inline bool LightPen_StartLate(const LightPenGeom &G, uint32_t Waited, uint16_t LeadLines, uint8_t D)
{
   return Waited > (uint32_t)LeadLines * G.CyclesPerLine + LightPen_LeadCycles + D;
}

// A touch screen's absolute position, in its own units, to the pen's (X in $D013 units unwrapped,
//  Y a raster line), through two reference points: where two touches landed on the panel, and the
//  pen positions they stand for.  Until a calibration sets them, the panel's logical range stands
//  for the visible frame, borders included (LightPen_TouchDefault), which an HDMI converter that
//  shows the whole frame gets close to.
struct LightPenTouchCal
{
   int32_t RawX[2], RawY[2];   // panel units
   int16_t PenX[2], PenY[2];   // latch units, lines
};

// The visible frame, borders included, as most displays show it
static inline uint16_t LightPen_TopLine(const LightPenGeom &G)    { return G.LinesPerFrame == 312 ? 16 : 22; }
static inline uint16_t LightPen_BottomLine(const LightPenGeom &G) { return G.LinesPerFrame == 312 ? 299 : 262; }

static inline LightPenTouchCal LightPen_TouchDefault(const LightPenGeom &G, int32_t MinX, int32_t MaxX,
                                                     int32_t MinY, int32_t MaxY)
{
   LightPenTouchCal C;
   C.RawX[0] = MinX; C.RawX[1] = MaxX;
   C.RawY[0] = MinY; C.RawY[1] = MaxY;
   C.PenX[0] = LightPen_MinX(G); C.PenX[1] = LightPen_MaxX(G);
   C.PenY[0] = (int16_t)LightPen_TopLine(G); C.PenY[1] = (int16_t)LightPen_BottomLine(G);
   return C;
}

// The two calibration targets, near the top left and bottom right of the text window (lines 51 to
//  250, $D013 12 to 171): the border hides sprites, so a program's cross for the aim shows only
//  inside it
#define LightPen_TextLeftX    12
#define LightPen_TextRightX   171
#define LightPen_TextTopLine  51
#define LightPen_TextBottomLine 250
#define LightPen_TargetInsetX 20    // 40 pixels
#define LightPen_TargetInsetY 25    // lines
static inline void LightPen_TouchTarget(const LightPenGeom &, uint8_t N, int16_t &X, int16_t &Y)
{
   X = N == 0 ? LightPen_TextLeftX + LightPen_TargetInsetX : LightPen_TextRightX - LightPen_TargetInsetX;
   Y = N == 0 ? LightPen_TextTopLine + LightPen_TargetInsetY : LightPen_TextBottomLine - LightPen_TargetInsetY;
}

// Whether two calibration touches are far enough apart, on both axes, to map from
static inline bool LightPen_TouchCalUsable(const LightPenTouchCal &C)
{
   const int32_t DX = C.RawX[1] - C.RawX[0], DY = C.RawY[1] - C.RawY[0];
   return (DX > 8 || DX < -8) && (DY > 8 || DY < -8);
}

static inline int32_t LightPen_TouchAxis(int32_t Raw, const int32_t R[2], const int16_t P[2])
{
   const int32_t D = R[1] - R[0];
   if (D == 0) return P[0];
   const float V = (float)(Raw - R[0]) * (float)(P[1] - P[0]) / (float)D;
   return P[0] + (int32_t)(V >= 0 ? V + 0.5f : V - 0.5f);  // nearest, either sign
}

static inline void LightPen_TouchToPen(const LightPenTouchCal &C, int32_t RawX, int32_t RawY,
                                       int32_t &X, int32_t &Y)
{
   X = LightPen_TouchAxis(RawX, C.RawX, C.PenX);
   Y = LightPen_TouchAxis(RawY, C.RawY, C.PenY);
}

// A touch on the text window's grid, as the TR's USB mouse registers serve it to a GEOS driver:
//  X in 2-pixel steps (0-159, a $D013 step from the window's left edge), Y in lines (0-199)
static inline void LightPen_TouchScreen(const LightPenTouchCal &C, int32_t RawX, int32_t RawY, uint8_t &X2, uint8_t &Y)
{
   int32_t PX, PY;
   LightPen_TouchToPen(C, RawX, RawY, PX, PY);
   PX -= LightPen_TextLeftX;
   PY -= LightPen_TextTopLine;
   X2 = (uint8_t)(PX < 0 ? 0 : PX > 159 ? 159 : PX);
   Y = (uint8_t)(PY < 0 ? 0 : PY > 199 ? 199 : PY);
}

// A touch on the 40 by 25 text screen: false outside it
static inline bool LightPen_TouchTextCell(const LightPenTouchCal &C, int32_t RawX, int32_t RawY, uint8_t &Col, uint8_t &Row)
{
   int32_t PX, PY;
   LightPen_TouchToPen(C, RawX, RawY, PX, PY);
   PX -= LightPen_TextLeftX;      // $D013 steps of 2 pixels: 4 to a character
   PY -= LightPen_TextTopLine;    // lines: 8 to a row
   if (PX < 0 || PY < 0 || PX >= 40 * 4 || PY >= 25 * 8) return false;
   Col = (uint8_t)(PX / 4);
   Row = (uint8_t)(PY / 8);
   return true;
}

// The calibration as it is saved, in 4 bytes: each touch's X and Y as a share of the panel's range,
//  0-255.  On a 16384 by 9600 panel a step is 64 by 38 units, under one $D013 step and about one
//  line.  All zero, as a settings reset leaves them, is none; a usable calibration can't be all zero
static inline uint8_t LightPen_TouchByte(int32_t Raw, int32_t Min, int32_t Max)
{
   if (Max <= Min) return 0;
   const int64_t Span = (int64_t)Max - Min;
   const int64_t V = (((int64_t)Raw - Min) * 510 + Span) / (2 * Span);  // nearest
   return (uint8_t)(V < 0 ? 0 : V > 255 ? 255 : V);
}

static inline int32_t LightPen_TouchFromByte(uint8_t B, int32_t Min, int32_t Max)
{
   return Min + (int32_t)(((int64_t)B * ((int64_t)Max - Min) * 2 + 255) / 510);
}

static inline void LightPen_TouchCalToBytes(const LightPenTouchCal &C, int32_t MinX, int32_t MaxX,
                                            int32_t MinY, int32_t MaxY, uint8_t B[4])
{
   for (uint8_t N = 0; N < 2; N++)
   {
      B[N * 2] = LightPen_TouchByte(C.RawX[N], MinX, MaxX);
      B[N * 2 + 1] = LightPen_TouchByte(C.RawY[N], MinY, MaxY);
   }
}

static inline bool LightPen_TouchBytesSaved(const uint8_t B[4]) { return B[0] | B[1] | B[2] | B[3]; }

// The saved calibration on a panel with that range; false if it can't be used
static inline bool LightPen_TouchCalFromBytes(const LightPenGeom &G, const uint8_t B[4], int32_t MinX,
                                              int32_t MaxX, int32_t MinY, int32_t MaxY, LightPenTouchCal &C)
{
   for (uint8_t N = 0; N < 2; N++)
   {
      C.RawX[N] = LightPen_TouchFromByte(B[N * 2], MinX, MaxX);
      C.RawY[N] = LightPen_TouchFromByte(B[N * 2 + 1], MinY, MaxY);
      LightPen_TouchTarget(G, N, C.PenX[N], C.PenY[N]);
   }
   return LightPen_TouchBytesSaved(B) && LightPen_TouchCalUsable(C);
}

// The full raster line from the low byte just read, given the previous low byte and the line's
//  bit 8 as last known: only 255 -> 0 crosses into 256; any other change to 0 is a new frame
static inline uint16_t LightPen_FullLine(uint8_t Low, uint8_t PrevLow, bool &Hi)
{
   if (Low == 0) Hi = (PrevLow == 0xFF);
   return (uint16_t)((Hi ? 0x100 : 0) | Low);
}
