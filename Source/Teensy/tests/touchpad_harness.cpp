// SPDX-License-Identifier: MIT
// touchpad_harness: TouchPad.h, the touch screen as a trackpad for the USB mouse registers,
// driven from stdin one command a line:
//   panel pal|ntsc MINX MAXX MINY MAXY   the panel's range, standing for the frame
//   touch 0|1 RAWX RAWY MS               a touch report at that time, printing "move DX DY" in counts
//   buttons MS                           printing "buttons B" at that time
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../MinimalBoot/Common/IO_Handlers/TouchPad.h"

int main()
{
   TouchPad T;
   LightPenTouchCal C = LightPen_TouchDefault(LightPen_PAL, 0, 1, 0, 1);
   char Line[128];
   while (fgets(Line, sizeof Line, stdin))
   {
      char Std[8];
      long A, B, D, E, F;
      if (sscanf(Line, "panel %7s %ld %ld %ld %ld", Std, &A, &B, &D, &E) == 5)
         C = LightPen_TouchDefault(strcmp(Std, "ntsc") ? LightPen_PAL : LightPen_NTSC, A, B, D, E);
      else if (sscanf(Line, "touch %ld %ld %ld %ld", &A, &B, &D, &F) == 4)
      {
         int32_t DX, DY;
         TouchPad_Report(T, A != 0, TouchPad_Counts(B, C.RawX, C.PenX, 8), TouchPad_Counts(D, C.RawY, C.PenY, 4),
                         (uint32_t)F, DX, DY);
         printf("move %ld %ld\n", (long)DX, (long)DY);
      }
      else if (sscanf(Line, "buttons %ld", &F) == 1) printf("buttons %u\n", TouchPad_Buttons(T, (uint32_t)F));
   }
   return 0;
}
