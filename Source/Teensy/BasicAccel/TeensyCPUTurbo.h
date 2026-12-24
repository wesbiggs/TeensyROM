// SPDX-License-Identifier: MIT
//
// TeensyCPU's speed: the Ultimate 64's turbo registers, and a governor that holds the emulated
// 6502 to the speed they select. The Ultimate keeps the VIC, SID and CIAs on the C64's clock
// and gives the CPU extra slots inside each 1 MHz cycle; every I/O access waits for a full
// cycle. TeensyCPU's chips are the real ones and each I/O access is already a bus cycle (a DMA),
// so only the CPU's own pace is missing: the governor lets the 6502 run as many cycles as real
// time, at the selected multiple of the C64's clock, has paid for.
//
// Registers, as https://1541u-documentation.readthedocs.io/en/latest/config/turbo_mode.html
// documents them for the U64 (the speed table is the U64's, not the U64E2's):
//   $D031  bits 0-3 speed index, bit 7 badline timing off. Turbo registers and TurboEnable modes.
//          TeensyCPU's own: with bits 0-3 at 15 (48x), bits 4-6 at 1-6 select 64, 80, 96, 128, 160
//          and 192x, and at 7 maximum. The U64 leaves them unused and Ultimate programs write
//          them as 0, so these keep their speeds; on an Ultimate the new values are 48x.
//   $D030  write bit 0: 0 = 1 MHz with badlines, 1 = the default speed and badline setting;
//          read bit 0: turbo on. TurboEnable mode only.
//   $D07A  (write) 1 MHz; $D07B (write) 20 MHz, the SuperCPU's pair. As $D031.
// In any other mode they are not answered here and go to the bus as before: on a 6569 they read
// $FF, but on a C128's VIC $D030 bit 0 is its own 2 MHz switch, which TurboEnable mode keeps
// from it.
//
// TEENSY_CPU_TURBO_MAX, maximum, has no governor: the 6502 runs as fast as the core does.
// Speed 0, 1 MHz, is the C64's own: IOH_TeensyCPU.c hands the program back to the 6510 for it,
// and watches the 6510's writes to these registers for a request to come back.
#ifndef TEENSY_CPU_TURBO_H
#define TEENSY_CPU_TURBO_H

#include <stdbool.h>
#include <stdint.h>

#ifndef BASIC_EMU_FN
#define BASIC_EMU_FN
#endif
#ifndef TEENSY_CPU_TURBO_CONST
#define TEENSY_CPU_TURBO_CONST
#endif

typedef enum {
   TeensyCPUTurbo_Manual,     // the default speed; the registers are not answered
   TeensyCPUTurbo_Registers,  // $D031 and $D07A/$D07B
   TeensyCPUTurbo_Enable,     // $D030, $D031 and $D07A/$D07B
} TeensyCPUTurboMode;

#define TEENSY_CPU_TURBO_TABLE   22   // the U64's 16 speeds and TeensyCPU's 6 above them
#define TEENSY_CPU_TURBO_MAX     22   // a speed index past the table: as fast as the core runs
#define TEENSY_CPU_TURBO_20MHZ   11   // $D07B's speed
#define TEENSY_CPU_TURBO_NOBAD   0x80 // $D031 bit 7

static const uint8_t TeensyCPUTurboMultiple[TEENSY_CPU_TURBO_TABLE] TEENSY_CPU_TURBO_CONST = {
   1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 16, 20, 24, 32, 40, 48, 64, 80, 96, 128, 160, 192 };

typedef struct {
   uint8_t Mode;            // TeensyCPUTurboMode
   uint8_t DefaultSpeed;    // 0-21, or TEENSY_CPU_TURBO_MAX
   bool DefaultNoBadlines;
   uint8_t Speed;           // in effect: 0-21, or TEENSY_CPU_TURBO_MAX
   bool NoBadlines;
   bool Changed;            // a register changed the speed since the governor last looked
} TeensyCPUTurboState;

static BASIC_EMU_FN __attribute__((unused)) void TeensyCPUTurboReset(TeensyCPUTurboState *T, uint8_t Mode,
                                                                    uint8_t DefaultSpeed, bool DefaultNoBadlines)
{
   T->Mode = Mode;
   T->DefaultSpeed = DefaultSpeed > TEENSY_CPU_TURBO_MAX ? TEENSY_CPU_TURBO_MAX : DefaultSpeed;
   T->DefaultNoBadlines = DefaultNoBadlines;
   T->Speed = T->DefaultSpeed;
   T->NoBadlines = DefaultNoBadlines;
   T->Changed = true;
}

static inline __attribute__((always_inline)) bool TeensyCPUTurboAnswers(const TeensyCPUTurboState *T, uint16_t Addr)
{
   if (T->Mode == TeensyCPUTurbo_Manual) return false;
   if (Addr == 0xd031 || Addr == 0xd07a || Addr == 0xd07b) return true;
   return Addr == 0xd030 && T->Mode == TeensyCPUTurbo_Enable;
}

// false: not a turbo register in this mode, the bus answers it
static BASIC_EMU_FN __attribute__((unused)) bool TeensyCPUTurboRead(const TeensyCPUTurboState *T, uint16_t Addr, uint8_t *Value)
{
   if (!TeensyCPUTurboAnswers(T, Addr)) return false;
   if (Addr == 0xd031)   // above 48x: 15, with bits 4-6 as written
   {
      uint8_t Speed = T->Speed <= 15 ? T->Speed : (uint8_t)(15 | (T->Speed - 15) << 4);
      *Value = (uint8_t)(Speed | (T->NoBadlines ? TEENSY_CPU_TURBO_NOBAD : 0));
   }
   else if (Addr == 0xd030) *Value = (uint8_t)(0xfe | (T->Speed != 0));
   else *Value = 0xff;   // $D07A/$D07B are write-only
   return true;
}

static BASIC_EMU_FN __attribute__((unused)) bool TeensyCPUTurboWrite(TeensyCPUTurboState *T, uint16_t Addr, uint8_t Value)
{
   if (!TeensyCPUTurboAnswers(T, Addr)) return false;
   uint8_t Speed = T->Speed;
   bool NoBadlines = T->NoBadlines;
   switch (Addr)
   {
      case 0xd031:
         Speed = Value & 15;
         if (Speed == 15 && (Value & 0x70)) Speed = (uint8_t)(15 + (Value >> 4 & 7));   // 16-21, or 22, maximum
         NoBadlines = Value & TEENSY_CPU_TURBO_NOBAD;
         break;
      case 0xd030:
         if (Value & 1) { Speed = T->DefaultSpeed; NoBadlines = T->DefaultNoBadlines; }
         else { Speed = 0; NoBadlines = false; }
         break;
      case 0xd07a: Speed = 0; break;
      default: Speed = TEENSY_CPU_TURBO_20MHZ; break;   // $D07B
   }
   if (Speed != T->Speed || NoBadlines != T->NoBadlines) T->Changed = true;
   T->Speed = Speed;
   T->NoBadlines = NoBadlines;
   return true;
}

// The governor. Rate is the 6502 cycles a microsecond of real time pays for, in 1/2^24ths: at 192x
// it is under 2^32, so Rate times a microsecond count under 2^30 fits in 64 bits.
// With badline timing on and the screen on, the Ultimate halts its CPU for the 40 cycles of each
// of the frame's 25 badlines; here that is charged as an average, a rate cut of 25 x 40 cycles
// in a frame, since the core does not know where the raster is.
typedef struct {
   uint32_t Rate;            // 0: no governor
   uint32_t AtuS;            // real time and Cycles when Rate was last set
   uint64_t AtCycles;
   uint32_t MaxLag;          // cycles behind that are dropped rather than caught up
} TeensyCPUPace;

#define TEENSY_CPU_PACE_LAG_US 2000   // a main loop pass that runs longer does not make the 6502 race after it

static BASIC_EMU_FN __attribute__((unused)) void TeensyCPUPaceSet(TeensyCPUPace *P, const TeensyCPUTurboState *T,
                                                                 uint32_t BusHz, uint32_t FrameCycles,
                                                                 bool ScreenOn, uint32_t NowuS, uint64_t Cycles)
{
   P->AtuS = NowuS;
   P->AtCycles = Cycles;
   if (T->Speed >= TEENSY_CPU_TURBO_MAX)
   {
      P->Rate = 0;
      P->MaxLag = 0;
      return;
   }
   uint64_t Rate = ((uint64_t)BusHz * TeensyCPUTurboMultiple[T->Speed] << 24) / 1000000u;
   if (!T->NoBadlines && ScreenOn && FrameCycles > 1000) Rate = Rate * (FrameCycles - 25 * 40) / FrameCycles;
   P->Rate = (uint32_t)Rate;
   P->MaxLag = (uint32_t)(Rate * TEENSY_CPU_PACE_LAG_US >> 24);
}

// The cycle count real time has paid for by NowuS. A lag past MaxLag is dropped: the 6502 then
// starts again from where it is, as the jiffy IRQ's timer does after a long slice.
static BASIC_EMU_FN __attribute__((unused)) uint64_t TeensyCPUPaceAllowed(TeensyCPUPace *P, uint32_t NowuS, uint64_t Cycles)
{
   uint32_t Elapsed = NowuS - P->AtuS;
   uint64_t Allowed = P->AtCycles + ((uint64_t)Elapsed * P->Rate >> 24);
   if (Allowed > Cycles + P->MaxLag)
   {
      P->AtuS = NowuS;
      P->AtCycles = Cycles;
      return Cycles;
   }
   if (Elapsed >= 0x40000000u)   // keep Elapsed * Rate in 64 bits on a long run at one speed
   {
      P->AtuS = NowuS;
      P->AtCycles = Allowed;
   }
   return Allowed;
}

#endif
