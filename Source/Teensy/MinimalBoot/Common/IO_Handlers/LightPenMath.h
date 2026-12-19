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

#define LightPen_FirstD        12    // first cycle after the X wrap: the left part of the line
#define LightPen_LastDGap      3
#define LightPen_MaxSlip       1     // cycles a strike may land late (8 pixels) before it moves a line down instead     // keep the strike this many cycles off the end of the line
#define LightPen_XOffset       46    // 4*D - 46 on a 6569
#define LightPen_LeadCycles    24    // wake this long before the target line starts (async start + skip + margin)
#define LightPen_MinCountdown  8     // a shorter wait stays on the bus instead
#define LightPen_SyncLines     4     // give up a job that has not synced within this many lines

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

static inline uint8_t LightPen_MinX(const LightPenGeom &G) { return LightPen_LatchX(G, LightPen_FirstD); }
static inline uint8_t LightPen_MaxX(const LightPenGeom &G)
{
   return LightPen_LatchX(G, G.CyclesPerLine - LightPen_LastDGap);
}

// The strike cycle for a $D013 value, nearest first, kept to the part of the line after the X wrap
static inline uint8_t LightPen_StrikeD(const LightPenGeom &G, uint8_t X)
{
   int32_t D = ((int32_t)X + LightPen_XOffset + 2) / 4 + LightPen_XTrim;
   if (D < LightPen_FirstD) D = LightPen_FirstD;
   if (D > G.CyclesPerLine - LightPen_LastDGap) D = G.CyclesPerLine - LightPen_LastDGap;
   return (uint8_t)D;
}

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
//  off the bus before taking it again, to be back about LightPen_LeadCycles before line To
//  starts.  0 means stay on the bus: To is this line or the next.  NextFrame counts a To equal to
//  From as a whole frame away, for the strike that has just landed on it.
static inline uint32_t LightPen_Countdown(const LightPenGeom &G, uint16_t From, uint32_t Elapsed, uint16_t To,
                                          bool NextFrame)
{
   uint32_t Lines = LightPen_LinesAhead(G, From, To);
   if (Lines == 0 && NextFrame) Lines = G.LinesPerFrame;
   if (Lines < 2) return 0;
   const int32_t Wait = (int32_t)(Lines * G.CyclesPerLine) - (int32_t)Elapsed - LightPen_LeadCycles;
   return Wait < LightPen_MinCountdown ? 0 : (uint32_t)Wait;
}

// The full raster line from the low byte just read, given the previous low byte and the line's
//  bit 8 as last known: only 255 -> 0 crosses into 256; any other change to 0 is a new frame
static inline uint16_t LightPen_FullLine(uint8_t Low, uint8_t PrevLow, bool &Hi)
{
   if (Low == 0) Hi = (PrevLow == 0xFF);
   return (uint16_t)((Hi ? 0x100 : 0) | Low);
}
