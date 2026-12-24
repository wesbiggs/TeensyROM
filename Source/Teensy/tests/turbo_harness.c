// SPDX-License-Identifier: MIT
// turbo_harness: TeensyCPUTurbo.h's registers in each mode, and the governor's arithmetic. Each
// check prints "ok NAME" or "FAIL NAME: what differed"; the exit status is the number that failed.
#include <stdio.h>
#include <string.h>

#include "../BasicAccel/TeensyCPUTurbo.h"

#define PAL_HZ    985250u   // Common_Defs.h's PALBusFreq
#define PAL_FRAME (312u * 63u)

static int Failed;

static void Check(const char *Name, bool Ok, const char *Detail)
{
   if (Ok) printf("ok %s\n", Name);
   else
   {
      printf("FAIL %s: %s\n", Name, Detail);
      Failed++;
   }
}

static void CheckU(const char *Name, unsigned long long Got, unsigned long long Want)
{
   char Detail[96];
   snprintf(Detail, sizeof Detail, "got %llu, want %llu", Got, Want);
   Check(Name, Got == Want, Detail);
}

static void CheckNear(const char *Name, unsigned long long Got, unsigned long long Want)
{
   char Detail[96];
   snprintf(Detail, sizeof Detail, "got %llu, want %llu give or take 1", Got, Want);
   Check(Name, Got + 1 >= Want && Got <= Want + 1, Detail);
}

static unsigned Read(const TeensyCPUTurboState *T, uint16_t Addr)
{
   uint8_t V = 0;
   return TeensyCPUTurboRead(T, Addr, &V) ? V : 0x100;   // 0x100: left to the bus
}

static void Modes(void)
{
   TeensyCPUTurboState T;
   TeensyCPUTurboReset(&T, TeensyCPUTurbo_Manual, 5, false);
   CheckU("manual: $D031 goes to the bus", Read(&T, 0xd031), 0x100);
   Check("manual: a $D031 write goes to the bus", !TeensyCPUTurboWrite(&T, 0xd031, 0), "taken");
   CheckU("manual: the default speed holds", T.Speed, 5);

   TeensyCPUTurboReset(&T, TeensyCPUTurbo_Registers, TEENSY_CPU_TURBO_MAX, false);
   CheckU("registers: $D030 goes to the bus", Read(&T, 0xd030), 0x100);
   Check("registers: a $D030 write goes to the bus", !TeensyCPUTurboWrite(&T, 0xd030, 0), "taken");
   CheckU("registers: maximum reads as 15 with bits 4-6 at 7", Read(&T, 0xd031), 0x7f);
   T.Changed = false;
   Check("registers: $D031 taken", TeensyCPUTurboWrite(&T, 0xd031, 0x83), "left to the bus");
   CheckU("registers: $D031 sets the speed", T.Speed, 3);
   Check("registers: $D031 bit 7 turns badline timing off", T.NoBadlines, "badlines on");
   Check("registers: a change is flagged", T.Changed, "not flagged");
   CheckU("registers: $D031 reads back", Read(&T, 0xd031), 0x83);
   T.Changed = false;
   TeensyCPUTurboWrite(&T, 0xd031, 0x83);
   Check("registers: the same value flags nothing", !T.Changed, "flagged");
   TeensyCPUTurboWrite(&T, 0xd07b, 0);
   CheckU("registers: $D07B selects 20 MHz", TeensyCPUTurboMultiple[T.Speed], 20);
   Check("registers: $D07B keeps the badline setting", T.NoBadlines, "changed");
   TeensyCPUTurboWrite(&T, 0xd07a, 0);
   CheckU("registers: $D07A selects 1 MHz", T.Speed, 0);
   CheckU("registers: $D07A reads $FF", Read(&T, 0xd07a), 0xff);
   CheckU("registers: $D032 goes to the bus", Read(&T, 0xd032), 0x100);
   CheckU("registers: a mirror of $D031 goes to the bus", Read(&T, 0xd071), 0x100);

   TeensyCPUTurboReset(&T, TeensyCPUTurbo_Enable, 9, true);
   CheckU("enable: turbo reads on at the default speed", Read(&T, 0xd030), 0xff);
   TeensyCPUTurboWrite(&T, 0xd030, 0xfe);
   CheckU("enable: bit 0 clear is 1 MHz", T.Speed, 0);
   Check("enable: bit 0 clear puts badlines back", !T.NoBadlines, "badlines off");
   CheckU("enable: turbo reads off", Read(&T, 0xd030), 0xfe);
   TeensyCPUTurboWrite(&T, 0xd030, 1);
   CheckU("enable: bit 0 set is the default speed", T.Speed, 9);
   Check("enable: bit 0 set is the default badline setting", T.NoBadlines, "badlines on");
   TeensyCPUTurboWrite(&T, 0xd031, 2);
   CheckU("enable: $D031 works here too", T.Speed, 2);

   // above 48x: bits 4-6 count only with bits 0-3 at 15
   TeensyCPUTurboReset(&T, TeensyCPUTurbo_Registers, 5, false);
   static const struct { uint8_t Value; unsigned Multiple; } Above[] = {
      { 0x1f, 64 }, { 0x2f, 80 }, { 0x3f, 96 }, { 0x4f, 128 }, { 0x5f, 160 }, { 0x6f, 192 },
   };
   bool Ok = true;
   for (size_t i = 0; i < sizeof Above / sizeof Above[0]; i++)
   {
      TeensyCPUTurboWrite(&T, 0xd031, Above[i].Value);
      Ok &= T.Speed < TEENSY_CPU_TURBO_MAX && TeensyCPUTurboMultiple[T.Speed] == Above[i].Multiple && Read(&T, 0xd031) == Above[i].Value;
   }
   Check("registers: bits 4-6 at 1-6 select 64 to 192x and read back", Ok, "a speed or its read-back differs");
   TeensyCPUTurboWrite(&T, 0xd031, 0x7f);
   CheckU("registers: bits 4-6 at 7 select maximum", T.Speed, TEENSY_CPU_TURBO_MAX);
   TeensyCPUTurboWrite(&T, 0xd031, 0xff);
   Check("registers: $FF is maximum without badline timing", T.Speed == TEENSY_CPU_TURBO_MAX && T.NoBadlines, "not");
   CheckU("registers: $FF reads back", Read(&T, 0xd031), 0xff);
   TeensyCPUTurboWrite(&T, 0xd031, 0x3e);
   CheckU("registers: bits 4-6 under another speed are ignored", T.Speed, 14);
   CheckU("registers: and read back as 0", Read(&T, 0xd031), 14);

   TeensyCPUTurboReset(&T, TeensyCPUTurbo_Enable, 200, false);
   CheckU("an out-of-range default is maximum", T.Speed, TEENSY_CPU_TURBO_MAX);
}

static void Pace(void)
{
   TeensyCPUTurboState T;
   TeensyCPUPace P;
   TeensyCPUTurboReset(&T, TeensyCPUTurbo_Registers, TEENSY_CPU_TURBO_MAX, false);
   TeensyCPUPaceSet(&P, &T, PAL_HZ, PAL_FRAME, true, 0, 0);
   CheckU("maximum: no governor", P.Rate, 0);

   TeensyCPUTurboWrite(&T, 0xd031, 0xef);     // 192x, badline timing off: Rate near 2^32
   TeensyCPUPaceSet(&P, &T, 1022727, 263 * 65, true, 0, 0);
   CheckNear("192x: a millisecond pays for 192 NTSC milliseconds", TeensyCPUPaceAllowed(&P, 1000, 0), 196364);

   TeensyCPUTurboWrite(&T, 0xd031, 0x80);     // 1x, badline timing off
   TeensyCPUPaceSet(&P, &T, PAL_HZ, PAL_FRAME, true, 1000, 5000);
   CheckU("1x: a millisecond pays for a millisecond of PAL cycles", TeensyCPUPaceAllowed(&P, 2000, 5000), 5000 + 985);
   CheckNear("1x: a second, within a cycle", TeensyCPUPaceAllowed(&P, 1001000, 5000 + 985000), 5000 + 985250);

   TeensyCPUTurboWrite(&T, 0xd031, 0x00);     // 1x, badline timing on
   TeensyCPUPaceSet(&P, &T, PAL_HZ, PAL_FRAME, true, 0, 0);
   const uint64_t Frame = TeensyCPUPaceAllowed(&P, 19950, 18000);    // a PAL frame, 19656 cycles, is 19950 us
   Check("1x with badlines: a frame pays for 1000 fewer cycles", Frame >= PAL_FRAME - 1002 && Frame <= PAL_FRAME - 998, "off");
   TeensyCPUPaceSet(&P, &T, PAL_HZ, PAL_FRAME, false, 0, 0);
   const uint64_t Blank = TeensyCPUPaceAllowed(&P, 19950, 18500);
   Check("1x with the screen off: no badlines", Blank >= PAL_FRAME - 2 && Blank <= PAL_FRAME + 2, "charged");

   TeensyCPUTurboWrite(&T, 0xd031, 0x8f);     // 48x
   TeensyCPUPaceSet(&P, &T, PAL_HZ, PAL_FRAME, true, 0, 0);
   CheckU("48x: a microsecond pays for 47 cycles", TeensyCPUPaceAllowed(&P, 1, 0), 47);
   CheckNear("48x: a millisecond pays for 48 ms of cycles", TeensyCPUPaceAllowed(&P, 1000, 0), 47292);

   TeensyCPUTurboWrite(&T, 0xd031, 0x80);
   TeensyCPUPaceSet(&P, &T, PAL_HZ, PAL_FRAME, true, 0, 0);
   CheckU("a lag past 2 ms is dropped, not raced after", TeensyCPUPaceAllowed(&P, 5000, 100), 100);
   CheckU("and the governor starts again from there", TeensyCPUPaceAllowed(&P, 6000, 100), 100 + 985);
   CheckU("a lag within 2 ms is caught up", TeensyCPUPaceAllowed(&P, 7500, 1085), 100 + 2463);

   TeensyCPUPaceSet(&P, &T, PAL_HZ, PAL_FRAME, true, 0xfffffc18u, 0);   // micros() wraps 1 ms later
   CheckU("across micros()'s wrap", TeensyCPUPaceAllowed(&P, 0x3e8u, 0), 1970);
   const uint64_t Long = TeensyCPUPaceAllowed(&P, 0x40000000u, 1000000000ull);
   const uint64_t After = TeensyCPUPaceAllowed(&P, 0x40000000u + 1000, Long);
   CheckU("a long run at one speed keeps counting", After - Long, 985);
}

int main(void)
{
   Modes();
   Pace();
   return Failed;
}
