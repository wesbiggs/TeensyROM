// SPDX-License-Identifier: MIT
// touch_gesture_harness: TouchGesture.h, driven from stdin one command a line:
//   panel MINX MAXX MINY MAXY   the panel's range
//   touch 0|1 X Y MS            a report; prints "tap X Y", "left", "right" or "up" when a lift ends one
#include <cstdint>
#include <cstdio>

#include "../MinimalBoot/Common/IO_Handlers/TouchGesture.h"

int main()
{
   TouchGestureState G;
   long MinX = 0, MaxX = 16383, MinY = 0, MaxY = 9599;
   char Line[128];
   while (fgets(Line, sizeof Line, stdin))
   {
      long A, B, C, D;
      if (sscanf(Line, "panel %ld %ld %ld %ld", &A, &B, &C, &D) == 4) { MinX = A; MaxX = B; MinY = C; MaxY = D; }
      else if (sscanf(Line, "touch %ld %ld %ld %ld", &A, &B, &C, &D) == 4)
      {
         switch (TouchGesture_Report(G, A != 0, B, C, (uint32_t)D, MinX, MaxX, MinY, MaxY))
         {
            case TouchGesture_Tap: printf("tap %ld %ld\n", (long)G.X0, (long)G.Y0); break;
            case TouchGesture_Left: printf("left\n"); break;
            case TouchGesture_Right: printf("right\n"); break;
            case TouchGesture_UpFromBottom: printf("up\n"); break;
            default: break;
         }
      }
   }
   return 0;
}
