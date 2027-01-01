// SPDX-License-Identifier: MIT
// Runs BusStream.h's cycle counting and packing on made-up isrPHI2 entries, one command per stdin line:
//   slots N        start a stream with a ring of N packets
//   run N          N cycles, each entered 0 to 29 ARM cycles late; data counts up
//   miss N         N cycles isrPHI2 is not run for
//   skip R N       the same, with gap reason R
//   reu N          a cycle whose handler runs an REU transfer that takes the N cycles after it
//   again          a second entry within the last cycle
//   send N         the host takes N packets
//   entries        all packets not yet sent: number, first cycle, then runs of cycles (cN) and gaps (gN:reasons)
//   last           the newest entry, as the bytes that go on the wire
//   state          cycles counted, cycles dropped, packets finished
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define BusStreamHostTest
#include "../BusStream.h"

static const double Cycle = 816e6 / 1022727.0;  // NTSC, ARM cycles
static double At;
static uint8_t Data;

static void Start(uint32_t Slots)
{
   memset(&BusStream, 0, sizeof BusStream);
   BusStream.Slots = Slots;
   BusStream.Ring = (BusStreamPacket *)calloc(Slots, sizeof(BusStreamPacket));
   const uint32_t Period = Cycle * 256 + 0.5;
   BusStream.Period = Period >> 8;
   BusStream.PeriodFrac = Period & 0xFF;
   At = 4294000000.0;  // the ARM cycle counter wraps about 1,200 cycles in
   BusStream.Next = (uint32_t)(uint64_t)(At + Cycle);
}

static void Record(double When, bool Transferred = false)
{
   const int32_t Missed = BusStreamMissed((uint32_t)(uint64_t)When);
   if (Missed < 0) return;
   BusStreamSkipTo(Missed);
   BusStreamRecord(0x1234, Data++, BusStreamRead | BusStreamBA, Transferred);
}

static void Print(const BusStreamPacket &P, uint32_t Entries)
{
   printf("%u @%u", P.Seq, P.Cycle);
   uint32_t Cycles = 0;
   for (uint32_t Num = 0; Num <= Entries; Num++)
   {
      const uint32_t Entry = Num < Entries ? P.Entry[Num] : (uint32_t)BusStreamGap;
      if (!(Entry & BusStreamGap)) { Cycles++; continue; }
      if (Cycles) printf(" c%u", Cycles);
      Cycles = 0;
      if (Num < Entries) printf(" g%u:%u", Entry >> 8, Entry & 0x7F);
   }
   printf("\n");
}

int main()
{
   char Line[80];
   uint32_t Late = 0;
   while (fgets(Line, sizeof Line, stdin))
   {
      unsigned A = 0, B = 0;
      if (sscanf(Line, "slots %u", &A) == 1) Start(A);
      else if (sscanf(Line, "run %u", &A) == 1)
         while (A--) { At += Cycle; Record(At + (Late = (Late + 7) % 30)); }
      else if (sscanf(Line, "miss %u", &A) == 1) At += Cycle * A;
      else if (sscanf(Line, "skip %u %u", &A, &B) == 2) { BusStream.Skip |= A; At += Cycle * B; }
      else if (sscanf(Line, "reu %u", &A) == 1) { At += Cycle; Record(At, true); At += Cycle * A; }
      else if (!strncmp(Line, "again", 5)) Record(At + Cycle * 0.4);
      else if (sscanf(Line, "send %u", &A) == 1) BusStream.Tail = BusStream.Tail + A;
      else if (!strncmp(Line, "entries", 7))
      {
         for (uint32_t Num = BusStream.Tail; Num < BusStream.Head; Num++) Print(BusStream.Ring[Num % BusStream.Slots], BusStreamEntries);
         if (BusStream.Put != NULL)
         {
            const BusStreamPacket &P = BusStream.Ring[BusStream.Head % BusStream.Slots];
            Print(P, BusStream.Put - P.Entry);
         }
      }
      else if (!strncmp(Line, "last", 4))
         printf("%02x %02x %02x %02x\n", ((const uint8_t *)(BusStream.Put - 1))[0], ((const uint8_t *)(BusStream.Put - 1))[1],
                ((const uint8_t *)(BusStream.Put - 1))[2], ((const uint8_t *)(BusStream.Put - 1))[3]);
      else if (!strncmp(Line, "state", 5)) printf("cycles %u dropped %u packets %u\n", BusStream.Cycle, BusStream.Dropped, BusStream.Head);
      else return 2;
   }
   return 0;
}
