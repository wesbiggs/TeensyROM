// SPDX-License-Identifier: MIT
// light_pen_pointer_harness: LightPenPointer.h against a C64's memory and VIC registers, one command a line:
//   poke ADDR VAL        set a byte (hex), as the program would
//   peek ADDR            print a byte (hex)
//   want 0|1 X Y         the thread's ask: show the pointer at sprite X, Y (decimal)
//   update               one update with the bus held; prints "sprite N" (ff for none) and "writes N"
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../MinimalBoot/Common/IO_Handlers/LightPenPointer.h"

static uint8_t Mem[0x10000];
static unsigned Writes;

struct SimBus
{
   bool Cycle(uint16_t Addr, bool Read, uint8_t &Data)
   {
      if (Read) Data = Mem[Addr];
      else { Mem[Addr] = Data; Writes++; }
      return true;
   }
};

int main()
{
   LightPenPointer P;
   SimBus B;
   Mem[0xdd00] = 0x97;   // bank 0, as the KERNAL leaves it
   Mem[0xd018] = 0x15;   // screen at $0400
   char Line[128];
   while (fgets(Line, sizeof Line, stdin))
   {
      unsigned A, V, X, Y;
      if (sscanf(Line, "poke %x %x", &A, &V) == 2) Mem[A & 0xffff] = (uint8_t)V;
      else if (sscanf(Line, "peek %x", &A) == 1) printf("%02x\n", Mem[A & 0xffff]);
      else if (sscanf(Line, "want %u %u %u", &V, &X, &Y) == 3) { P.Wanted = V != 0; P.X = (uint16_t)X; P.Y = (uint8_t)Y; P.Dirty = true; }
      else if (!strncmp(Line, "update", 6))
      {
         Writes = 0;
         LightPen_PtrUpdate(B, P);
         printf("sprite %02x\nwrites %u\n", P.Sprite, Writes);
      }
   }
   return 0;
}
