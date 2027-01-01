// SPDX-License-Identifier: MIT
#pragma once

// Gestures on a USB touch screen (LightPenTouch.h reads it), told apart when the finger lifts:
//   a tap, which hardly moved and was short;
//   a swipe left or right, mostly sideways across a fifth of the panel;
//   a swipe up from the bottom border, starting in the panel's bottom 15% and rising a quarter of it,
//    which takes the TR back to its menu.
// Plain arithmetic, so the host harness (tests/touch_gesture_harness.cpp) runs the same code the firmware does.

#include <stdint.h>

#define TouchGesture_TapmS        500
#define TouchGesture_SwipemS      1000
#define TouchGesture_SwipeUpmS    1500
#define TouchGesture_BottomPct    85   // a swipe up starts below this share of the panel's height
#define TouchGesture_TapSlopDiv   32   // a tap moves at most 1/32 of the panel either way

enum TouchGestures
{
   TouchGesture_None = 0,
   TouchGesture_Tap,
   TouchGesture_Left,
   TouchGesture_Right,
   TouchGesture_UpFromBottom,
};

struct TouchGestureState
{
   bool     Down = false;
   int32_t  X0 = 0, Y0 = 0, X = 0, Y = 0;   // where the finger landed, and where it is (panel units)
   uint32_t DownmS = 0;
};

// One report.  Returns the gesture a lift ends, with the landing place in X0, Y0.
static inline uint8_t TouchGesture_Report(TouchGestureState &G, bool Down, int32_t X, int32_t Y, uint32_t Now,
                                          int32_t MinX, int32_t MaxX, int32_t MinY, int32_t MaxY)
{
   if (Down)
   {
      if (!G.Down) { G.X0 = X; G.Y0 = Y; G.DownmS = Now; }
      G.X = X;
      G.Y = Y;
      G.Down = true;
      return TouchGesture_None;
   }
   if (!G.Down) return TouchGesture_None;
   G.Down = false;
   const int32_t RangeX = MaxX - MinX, RangeY = MaxY - MinY;
   if (RangeX <= 0 || RangeY <= 0) return TouchGesture_None;
   const int32_t DX = G.X - G.X0, DY = G.Y - G.Y0;   // down is positive
   const int32_t AX = DX < 0 ? -DX : DX, AY = DY < 0 ? -DY : DY;
   const uint32_t Held = Now - G.DownmS;
   if (Held <= TouchGesture_TapmS && AX <= RangeX / TouchGesture_TapSlopDiv && AY <= RangeY / TouchGesture_TapSlopDiv)
      return TouchGesture_Tap;
   if (Held <= TouchGesture_SwipeUpmS && (int64_t)(G.Y0 - MinY) * 100 >= (int64_t)RangeY * TouchGesture_BottomPct &&
       -DY >= RangeY / 4 && AX * 2 <= -DY)
      return TouchGesture_UpFromBottom;
   if (Held <= TouchGesture_SwipemS && AX >= RangeX / 5 && AY * 2 <= AX)
      return DX < 0 ? TouchGesture_Left : TouchGesture_Right;
   return TouchGesture_None;
}

// A finger gone with the panel: no gesture
static inline void TouchGesture_Cancel(TouchGestureState &G) { G.Down = false; }
