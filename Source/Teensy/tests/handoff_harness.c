// SPDX-License-Identifier: MIT
// handoff_harness: TeensyCPUHandoff.h's park routine and resume code, run on Cpu6502.h against a
// flat 64 KB with the IO2 page served from the resume stub, as the TeensyROM serves it. Each
// check prints "ok NAME" or "FAIL NAME: what differed"; the exit status is the number that failed.
#include <stdio.h>
#include <string.h>

#include "../BasicAccel/Cpu6502.h"
#include "../BasicAccel/TeensyCPUHandoff.h"

static uint8_t Mem[0x10000];
static uint8_t Stub[TEENSY_CPU_STUB_LEN];
static bool StubOn;
static unsigned Writes01;   // stores to $01, which the park loop makes only when the port must change

static inline uint8_t Cpu6502Read(uint16_t Addr)
{
   if (StubOn && (uint16_t)(Addr - TEENSY_CPU_STUB_AT) < TEENSY_CPU_STUB_LEN) return Stub[Addr - TEENSY_CPU_STUB_AT];
   return Mem[Addr];
}

static inline const uint8_t *Cpu6502Code(uint16_t PC) { (void)PC; return NULL; }

static inline void Cpu6502Write(uint16_t Addr, uint8_t Value)
{
   if (Addr == 1) Writes01++;
   Mem[Addr] = Value;
}

static inline void Cpu6502Modify(uint16_t Addr, uint8_t Old, uint8_t New)
{
   Cpu6502Write(Addr, Old);
   Cpu6502Write(Addr, New);
}

static inline bool Cpu6502IrqLine(void) { return false; }
static inline bool Cpu6502TakeNmi(void) { return false; }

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

static void CheckX(const char *Name, unsigned Got, unsigned Want)
{
   char Detail[64];
   snprintf(Detail, sizeof Detail, "got $%x, want $%x", Got, Want);
   Check(Name, Got == Want, Detail);
}

static void Nmi(Cpu6502 *Cpu)
{
   Cpu6502Interrupt(Cpu, CPU6502_VECTOR_NMI, 0);
   Cpu->Cycles += 7;
}

static bool InLoop(uint16_t PC) { return PC >= 0x1fe6 && PC < 0x1ff9; }

int main(void)
{
   memcpy(&Mem[TEENSY_CPU_PARK_AT], TeensyCPUParkCode, TEENSY_CPU_PARK_LEN);
   Mem[0xfffa] = TEENSY_CPU_PARK_AT & 0xff;   // the RAM vector: a program with the KERNAL banked out
   Mem[0xfffb] = TEENSY_CPU_PARK_AT >> 8;
   Mem[0] = 0x2f;
   Mem[1] = 0x35;

   // a program at $C123 with its own registers, interrupted
   Cpu6502 Cpu;
   memset(&Cpu, 0, sizeof Cpu);
   Cpu.PC = 0xc123;
   Cpu.A = 0x11;
   Cpu.X = 0x22;
   Cpu.Y = 0x33;
   Cpu.S = 0xe0;
   Cpu.P = 0x20 | CPU6502_C | CPU6502_V;
   Nmi(&Cpu);
   Cpu6502Run(&Cpu, Cpu.Cycles + 200);
   Check("park: the 6510 ends in the loop", InLoop(Cpu.PC), "elsewhere");
   CheckX("park: counted in", Mem[TEENSY_CPU_PARK_COUNT], 1);
   CheckX("park: the port follows the requested bits", Mem[1], 0x37);
   CheckX("park: S kept", Mem[TEENSY_CPU_PARK_S], 0xe0 - 8);

   const unsigned Stores = Writes01;
   Cpu6502Run(&Cpu, Cpu.Cycles + 2000);
   CheckX("park: the loop stores nothing while the port is right", Writes01, Stores);
   Mem[1] = 0xf7;   // the 6510's input bits read as they read
   Cpu6502Run(&Cpu, Cpu.Cycles + 2000);
   CheckX("park: input bits do not make it store", Writes01, Stores);
   Mem[TEENSY_CPU_PARK_PORT] = TEENSY_CPU_PARK_RAM;
   Cpu6502Run(&Cpu, Cpu.Cycles + 200);
   CheckX("park: RAM everywhere on request", Mem[1] & 7, 4);
   Check("park: still in the loop", InLoop(Cpu.PC), "left it");

   TeensyCPURegs R;
   const uint8_t S = Mem[TEENSY_CPU_PARK_S];
   TeensyCPUParkRegs(S, &Mem[0x100 + S + 1], &R);
   CheckX("regs: PC", R.PC, 0xc123);
   CheckX("regs: A", R.A, 0x11);
   CheckX("regs: X", R.X, 0x22);
   CheckX("regs: Y", R.Y, 0x33);
   CheckX("regs: S", R.S, 0xe0);
   CheckX("regs: P", R.P, 0x20 | CPU6502_C | CPU6502_V);
   CheckX("regs: $00", R.Ddr, 0x2f);
   CheckX("regs: $01", R.Port, 0x35);

   // RESTORE while parked: counted again, and back to the loop
   Mem[TEENSY_CPU_PARK_PORT] = TEENSY_CPU_PARK_IO;
   Nmi(&Cpu);
   Cpu6502Run(&Cpu, Cpu.Cycles + 200);
   CheckX("park: a second NMI counts", Mem[TEENSY_CPU_PARK_COUNT], 2);
   Check("park: and parks again", InLoop(Cpu.PC), "elsewhere");

   // back to a program at $4567 with other registers and all RAM ($34)
   TeensyCPURegs To = { 0x4567, 0xa5, 0x5a, 0xc3, 0x40, CPU6502_N | CPU6502_Z | CPU6502_D | 0x20, 0x2f, 0x34 };
   uint8_t Frame[3], Tail[TEENSY_CPU_TAIL_LEN];
   uint16_t FrameAt, TailAt;
   Check("resume: code made", TeensyCPUResumeCode(&To, Stub, Frame, &FrameAt, Tail, &TailAt), "refused");
   Check("resume: the code ends before the stub's NOPs", Stub[TEENSY_CPU_STUB_LEN - 1] == 0xea, "it runs to the end");
   StubOn = true;
   Mem[0x318] = TEENSY_CPU_STUB_AT & 0xff;   // as the KERNAL's $FE43 would reach it
   Mem[0xfffa] = TEENSY_CPU_STUB_AT & 0xff;
   Mem[0xfffb] = TEENSY_CPU_STUB_AT >> 8;
   Nmi(&Cpu);
   Cpu6502Run(&Cpu, Cpu.Cycles + 200);
   CheckX("resume: the stub counts in", Mem[TEENSY_CPU_STUB_COUNT], 1);
   Check("resume: and spins", Cpu.PC >= TEENSY_CPU_STUB_AT + 3 && Cpu.PC < TEENSY_CPU_STUB_AT + 6, "elsewhere");
   memcpy(&Mem[FrameAt], Frame, sizeof Frame);
   memcpy(&Mem[TailAt], Tail, sizeof Tail);
   Mem[0x4567] = 0x02;   // a JAM to stop at
   Stub[TEENSY_CPU_STUB_SPIN] = TEENSY_CPU_STUB_GO;
   Cpu6502Stop Stop = Cpu6502Run(&Cpu, Cpu.Cycles + 200);
   CheckX("resume: reaches the program", Cpu.PC, 0x4567);
   CheckX("resume: stopped there", Stop, Cpu6502_Jam);
   CheckX("resume: A", Cpu.A, 0xa5);
   CheckX("resume: X", Cpu.X, 0x5a);
   CheckX("resume: Y", Cpu.Y, 0xc3);
   CheckX("resume: S", Cpu.S, 0x40);
   CheckX("resume: P", Cpu.P | 0x20, To.P);
   CheckX("resume: $00", Mem[0], 0x2f);
   CheckX("resume: $01", Mem[1], 0x34);
   Check("resume: the tail is below the frame", TailAt + TEENSY_CPU_TAIL_LEN <= FrameAt, "overlaps");

   To.S = 7;
   Check("resume: refused without room on the stack page", !TeensyCPUResumeCode(&To, Stub, Frame, &FrameAt, Tail, &TailAt), "made");
   return Failed;
}
