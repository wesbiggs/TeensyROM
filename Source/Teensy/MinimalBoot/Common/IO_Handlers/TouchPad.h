// SPDX-License-Identifier: MIT
#pragma once

// A USB touch screen as a trackpad, for software that reads the TR's USB mouse registers
//  (USBMouse.c), such as GEOS with the TR driver.  It all moves relative to where the pointer is:
//  a finger dragged anywhere moves the pointer by as much as the finger moved over the picture,
//  and a tap is a left click.  A tap and then a touch soon after holds the button down while the
//  finger drags, as on a laptop, so a quick double tap is a double click.  The driver can't be
//  told where the finger is, since it keeps its own pointer.  Plain arithmetic, so the host
//  harness (tests/touchpad_harness.cpp) runs the same code the firmware does.

#include "LightPenMath.h"

#define TouchPad_TapmS      250   // a touch this short, that hardly moved, is a tap
#define TouchPad_TapSlop    24    // counts of travel (6 pixels) a tap may have
#define TouchPad_ClickmS    60    // how long a tap's click holds the button: several frames
#define TouchPad_ReleasemS  40    // the gap between a tap's click and a drag's press, so a double tap is two clicks
#define TouchPad_DragGapmS  300   // a touch this soon after a tap drags with the button held

struct TouchPad
{
   bool     Down = false;
   bool     Holding = false;      // tap and drag: the button is held while the finger is down
   bool     LastWasTap = false;
   int32_t  LastX = 0, LastY = 0; // counts
   int32_t  Travel = 0;
   uint32_t DownmS = 0, TapUpmS = 0, ClickEndmS = 0;
};

// A panel position in mouse counts, 4 to a pixel: PerUnit is 8 across ($D013 units are 2 pixels)
//  and 4 down (lines).  Over the picture the calibration (or the panel's range) puts it in
static inline int32_t TouchPad_Counts(int32_t Raw, const int32_t R[2], const int16_t P[2], int32_t PerUnit)
{
   const int64_t D = (int64_t)R[1] - R[0];
   if (D == 0) return 0;
   return (int32_t)(((int64_t)Raw - R[0]) * (P[1] - P[0]) * PerUnit / D);
}

// One touch report, the finger's position in counts.  DX, DY are the counts to add to the mouse's
static inline void TouchPad_Report(TouchPad &T, bool Down, int32_t X, int32_t Y, uint32_t Now,
                                   int32_t &DX, int32_t &DY)
{
   DX = DY = 0;
   if (Down && !T.Down)
   {  // a new touch starts where the finger is, without moving the pointer
      T.Holding = T.LastWasTap && Now - T.TapUpmS <= TouchPad_DragGapmS;
      T.DownmS = Now;
      T.Travel = 0;
   }
   else if (Down)
   {
      DX = X - T.LastX;
      DY = Y - T.LastY;
      T.Travel += (DX < 0 ? -DX : DX) + (DY < 0 ? -DY : DY);
   }
   else if (T.Down)
   {
      const bool Tap = !T.Holding && Now - T.DownmS <= TouchPad_TapmS && T.Travel <= TouchPad_TapSlop;
      if (Tap)
      {
         T.ClickEndmS = Now + TouchPad_ClickmS;
         T.TapUpmS = Now;
      }
      T.LastWasTap = Tap;
      T.Holding = false;
   }
   if (Down) { T.LastX = X; T.LastY = Y; }
   T.Down = Down;
}

// The buttons the touch screen holds now: bit 0, the left
static inline uint8_t TouchPad_Buttons(const TouchPad &T, uint32_t Now)
{
   if ((int32_t)(T.ClickEndmS - Now) > 0) return 1;
   if (T.Holding && (int32_t)(Now - T.ClickEndmS) >= TouchPad_ReleasemS) return 1;
   return 0;
}
