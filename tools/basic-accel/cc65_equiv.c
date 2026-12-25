// SPDX-License-Identifier: MIT
// cc65_equiv: Cc65Rt.h's ports of cc65's runtime routines for longs against the routines
// themselves. Each case lays the routines out at random addresses with a random zero page, runs a
// random state through a JSR (or a JMP) to one of them on the 6502, then again with the hooks on,
// and compares the registers, the cycle count, all 64K and the dirty bits. Then two cases that
// must not take a hook: a routine a program has written over, and one the banking has hidden.
// Prints "ok NAME answered/cases" or "FAIL NAME: case N, what differed"; the exit status is the
// number that failed.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BASIC_EMU_CC65
#include "../../Source/Teensy/BasicAccel/BasicEmu.h"

static inline uint8_t BasicEmuBusRead(uint16_t Addr) { return (uint8_t)(Addr >> 8); }
static inline void BasicEmuBusWrite(uint16_t Addr, uint8_t Value) { (void)Addr, (void)Value; }
static inline bool Cpu6502IrqLine(void) { return false; }
static inline bool Cpu6502TakeNmi(void) { return false; }

static uint8_t Basic[0x2000], Kernal[0x2000], Ram[0x10000];
static uint32_t Seed = 0xcc65c64;

static uint32_t Rand(void)
{
   Seed ^= Seed << 13;
   Seed ^= Seed >> 17;
   Seed ^= Seed << 5;
   return Seed;
}

static unsigned Below(unsigned N) { return Rand() % N; }

// The zero page a case's runtime uses
typedef struct { uint8_t Sp, Sreg, Ptr1, Tmp1; } Zp;

// Writes routine Id at At into Ram, its fields from Z and Sub; returns its length
static unsigned Emit(unsigned Id, uint16_t At, const Zp *Z, uint16_t Sub)
{
   const uint16_t *Sig = Cc65RtSig[Id];
   unsigned i = 0;
   for (; Sig[i] != CC65_F_END; i++)
   {
      uint8_t B;
      switch (Sig[i])
      {
         case CC65_F_SP: B = Z->Sp; break;
         case CC65_F_SP1: B = (uint8_t)(Z->Sp + 1); break;
         case CC65_F_SREG: B = Z->Sreg; break;
         case CC65_F_SREG1: B = (uint8_t)(Z->Sreg + 1); break;
         case CC65_F_PTR1: B = Z->Ptr1; break;
         case CC65_F_PTR11: B = (uint8_t)(Z->Ptr1 + 1); break;
         case CC65_F_TMP1: B = Z->Tmp1; break;
         case CC65_F_SUBLO: B = (uint8_t)Sub; break;
         case CC65_F_SUBHI: B = (uint8_t)(Sub >> 8); break;
         default: B = (uint8_t)Sig[i]; break;
      }
      Ram[(uint16_t)(At + i)] = B;
   }
   return i;
}

static const char *const Names[Cc65Rt_Count] = {
   "", "decsp4", "pusheax", "ldeaxysp", "ldeaxi", "steaxysp", "addysp1", "addysp",
   "tosaddeax", "tosandeax", "tosoreax", "tosxoreax",
};

// Four distinct zero-page fields, sp and sreg and ptr1 pairs, from $02 up
static Zp RandomZp(void)
{
   Zp Z;
   for (;;)
   {
      Z.Sp = (uint8_t)(2 + Below(253));
      Z.Sreg = (uint8_t)(2 + Below(253));
      Z.Ptr1 = (uint8_t)(2 + Below(253));
      Z.Tmp1 = (uint8_t)(2 + Below(254));
      const unsigned A[4] = { Z.Sp, Z.Sreg, Z.Ptr1, Z.Tmp1 }, L[4] = { 2, 2, 2, 1 };
      bool Ok = true;
      for (int i = 0; i < 4; i++)
         for (int j = i + 1; j < 4; j++)
            if (A[i] < A[j] + L[j] && A[j] < A[i] + L[i]) Ok = false;
      if (Ok) return Z;
   }
}

// An address for a long: mostly plain RAM, sometimes on a page's edge, in I/O, the zero page or the
// stack, under a ROM, or wrapping past $FFFF
static uint16_t RandomData(void)
{
   switch (Below(12))
   {
      case 5: return (uint16_t)(0xa000 + Below(0x2000));
      case 6: return (uint16_t)(0xe000 + Below(0x1ff8));
      case 0: return (uint16_t)(0x3000 + Below(0x7000)) | 0xfc;
      case 1: return (uint16_t)(0x3000 + Below(0x7000)) | (0xfd + Below(3));
      case 2: return (uint16_t)(0xd000 + Below(0x1000));
      case 3: return (uint16_t)Below(0x200);
      case 4: return (uint16_t)(0xfff8 + Below(8));
      default: return (uint16_t)(0x3000 + Below(0x7000));
   }
}

// Where each routine lands in a case, and the caller
typedef struct {
   Zp Z;
   uint16_t At[Cc65Rt_Count];
   uint16_t Caller;   // JSR target / JAM, or for a JMP, JMP target with a JAM to return to
   uint16_t Return;   // a JMP's: where its RTS goes
   bool Jmp;
} Layout;

// The runtime at random places in $0800-$2FFF, each routine at a random offset in its own page,
// so its branches cross pages in some cases; the caller at $0400 + a random offset
static void Lay(Layout *L)
{
   L->Z = RandomZp();
   memset(L->At, 0, sizeof L->At);
   unsigned Page = 0x08;
   for (unsigned Id = Cc65Rt_Decsp4; Id < Cc65Rt_Count; Id++)
   {
      if (Id == Cc65Rt_Addysp) continue;  // addysp1's second byte
      L->At[Id] = (uint16_t)(Page << 8 | (Below(2) ? 0xe0 + Below(0x20) : Below(0xe0)));
      Page += 2 + Below(2);  // a routine at a page's end runs into the next page
   }
   L->At[Cc65Rt_Addysp] = (uint16_t)(L->At[Cc65Rt_Addysp1] + 1);
   L->Caller = (uint16_t)(0x400 + Below(0x300));
   L->Return = (uint16_t)(0x780 + Below(0x40));
   L->Jmp = Below(8) == 0;
}

static void EmitAll(const Layout *L)
{
   for (unsigned Id = Cc65Rt_Decsp4; Id < Cc65Rt_Count; Id++)
   {
      if (Id == Cc65Rt_Addysp) continue;
      const unsigned Sub = Cc65RtSubOf[Id];
      Emit(Id, L->At[Id], &L->Z, Sub ? L->At[Sub] : 0);
   }
}

// The caller for routine Id at PC, the JAM it stops at after
static uint16_t EmitCaller(const Layout *L, unsigned Id, Cpu6502 *Cpu)
{
   Ram[L->Caller] = L->Jmp ? 0x4c : 0x20;
   Ram[(uint16_t)(L->Caller + 1)] = (uint8_t)L->At[Id];
   Ram[(uint16_t)(L->Caller + 2)] = (uint8_t)(L->At[Id] >> 8);
   Ram[(uint16_t)(L->Caller + 3)] = 0x02;
   if (!L->Jmp) return (uint16_t)(L->Caller + 3);
   // a JMP's RTS goes to Return + 1: what a JSR at Return - 2 would have pushed
   Ram[0x100 | Cpu->S] = (uint8_t)(L->Return >> 8);
   Ram[0x100 | (uint8_t)(Cpu->S - 1)] = (uint8_t)L->Return;
   Cpu->S -= 2;
   Ram[(uint16_t)(L->Return + 1)] = 0x02;
   return (uint16_t)(L->Return + 1);
}

typedef struct {
   Cpu6502 Cpu;
   uint8_t Ram[0x10000], Dirty[0x2000];
   Cpu6502Stop Stop;
} Outcome;

static Outcome Native, Hooked;

static void RunCase(Outcome *O, const Cpu6502 *Start, uint8_t Port, bool On)
{
   BasicEmuInit(Ram, Basic, Kernal, NULL, 0);
   Cc65Rt.On = On;
   Cpu6502Write(1, Port);
   memset(BasicEmu.Dirty, 0, sizeof BasicEmu.Dirty);
   O->Cpu = *Start;
   O->Stop = Cpu6502Run(&O->Cpu, O->Cpu.Cycles + 100000);
   memcpy(O->Ram, BasicEmu.Ram, sizeof O->Ram);
   memcpy(O->Dirty, BasicEmu.Dirty, sizeof O->Dirty);
}

// What differs between Native and Hooked, or NULL
static const char *Differ(char *Why, size_t Len)
{
   const Cpu6502 *N = &Native.Cpu, *H = &Hooked.Cpu;
   if (Native.Stop != Hooked.Stop) return "the stop";
   if (N->PC != H->PC || N->A != H->A || N->X != H->X || N->Y != H->Y || N->S != H->S || N->P != H->P)
   {
      snprintf(Why, Len, "registers: PC %04x/%04x A %02x/%02x X %02x/%02x Y %02x/%02x S %02x/%02x P %02x/%02x", N->PC, H->PC,
               N->A, H->A, N->X, H->X, N->Y, H->Y, N->S, H->S, N->P, H->P);
      return Why;
   }
   if (N->Cycles != H->Cycles)
   {
      snprintf(Why, Len, "cycles %llu/%llu", (unsigned long long)N->Cycles, (unsigned long long)H->Cycles);
      return Why;
   }
   for (unsigned a = 0; a < 0x10000; a++)
      if (Native.Ram[a] != Hooked.Ram[a])
      {
         snprintf(Why, Len, "RAM $%04x %02x/%02x", a, Native.Ram[a], Hooked.Ram[a]);
         return Why;
      }
   for (unsigned i = 0; i < sizeof Native.Dirty; i++)
      if (Native.Dirty[i] != Hooked.Dirty[i])
      {
         snprintf(Why, Len, "dirty bits at $%04x", i * 8);
         return Why;
      }
   return NULL;
}

static const uint8_t Ports[] = { 0x37, 0x36, 0x35, 0x34 };

static int Routine(unsigned Id, unsigned Cases)
{
   unsigned Answered = 0;
   char Why[160];
   for (unsigned n = 0; n < Cases; n++)
   {
      for (unsigned a = 0; a < 0x10000; a++) Ram[a] = (uint8_t)Rand();
      Layout L;
      Lay(&L);
      EmitAll(&L);
      Cpu6502 Cpu;
      memset(&Cpu, 0, sizeof Cpu);
      Cpu.A = (uint8_t)Rand();
      Cpu.X = (uint8_t)Rand();
      Cpu.Y = (uint8_t)Rand();
      Cpu.S = (uint8_t)Rand();
      Cpu.P = (uint8_t)((Rand() & ~(CPU6502_D | CPU6502_B)) | CPU6502_U);
      if (Below(10) == 0) Cpu.P |= CPU6502_D;
      Cpu.Cycles = Rand();
      if (Id == Cc65Rt_Ldeaxysp && Below(2)) Cpu.Y = (uint8_t)(3 + Below(16));
      if (Id == Cc65Rt_Steaxysp && Below(2)) Cpu.Y = (uint8_t)Below(16);
      const uint16_t Data = RandomData();
      Ram[L.Z.Sp] = (uint8_t)Data;
      Ram[(uint8_t)(L.Z.Sp + 1)] = (uint8_t)(Data >> 8);
      if (Id == Cc65Rt_Ldeaxi)
      {
         const uint16_t P = RandomData();
         Cpu.A = (uint8_t)P;
         Cpu.X = (uint8_t)(P >> 8);
      }
      EmitCaller(&L, Id, &Cpu);
      Cpu.PC = L.Caller;
      const uint8_t Port = Ports[Below(4)];
      RunCase(&Native, &Cpu, Port, false);
      RunCase(&Hooked, &Cpu, Port, true);
      Answered += Cc65Rt.Calls[Id] - Cc65Rt.Declined[Id];
      const char *D = Differ(Why, sizeof Why);
      if (D)
      {
         printf("FAIL %s: case %u, %s\n", Names[Id], n, D);
         return 1;
      }
   }
   // most cases must have taken the hook, or the comparison proved nothing
   if (Answered < Cases / 2)
   {
      printf("FAIL %s: answered only %u of %u\n", Names[Id], Answered, Cases);
      return 1;
   }
   printf("ok %s %u/%u\n", Names[Id], Answered, Cases);
   return 0;
}

// A hook, then the program writes over the routine (pusheax's LDY #3 becomes LDY #2): the next
// call must run the new bytes
static int WrittenOver(void)
{
   char Why[160];
   for (unsigned n = 0; n < 200; n++)
   {
      for (unsigned a = 0x200; a < 0x10000; a++) Ram[a] = (uint8_t)Rand();
      Layout L;
      Lay(&L);
      L.Jmp = false;
      EmitAll(&L);
      Ram[L.Z.Sp] = 0x00;
      Ram[(uint8_t)(L.Z.Sp + 1)] = 0x60;
      Cpu6502 Cpu;
      memset(&Cpu, 0, sizeof Cpu);
      Cpu.S = 0xff;
      Cpu.P = CPU6502_U;
      const uint16_t Stop = EmitCaller(&L, Cc65Rt_Pusheax, &Cpu);
      // the caller, then after its JAM: STA the routine's LDY operand, JSR again, JAM
      const uint16_t Operand = (uint16_t)(L.At[Cc65Rt_Pusheax] + 5);
      const uint8_t Then[] = { 0xa9, 0x02, 0x8d, (uint8_t)Operand, (uint8_t)(Operand >> 8),
                               0x20, (uint8_t)L.At[Cc65Rt_Pusheax], (uint8_t)(L.At[Cc65Rt_Pusheax] >> 8), 0x02 };
      memcpy(&Ram[Stop + 1], Then, sizeof Then);
      Cpu.PC = L.Caller;
      Outcome *Os[2] = { &Native, &Hooked };
      for (int k = 0; k < 2; k++)
      {
         BasicEmuInit(Ram, Basic, Kernal, NULL, 0);
         Cc65Rt.On = k == 1;
         Outcome *O = Os[k];
         O->Cpu = Cpu;
         O->Stop = Cpu6502Run(&O->Cpu, 100000);
         if (O->Stop != Cpu6502_Jam || O->Cpu.PC != Stop)
         {
            printf("FAIL written over: case %u, the first call (%s) stopped at $%04x, not $%04x (caller $%04x, pusheax $%04x, decsp4 $%04x)\n", n, k ? "hooked" : "native", O->Cpu.PC, Stop, L.Caller, L.At[Cc65Rt_Pusheax], L.At[Cc65Rt_Decsp4]);
            return 1;
         }
         O->Cpu.PC++;
         O->Stop = Cpu6502Run(&O->Cpu, O->Cpu.Cycles + 100000);
         memcpy(O->Ram, BasicEmu.Ram, sizeof O->Ram);
         memcpy(O->Dirty, BasicEmu.Dirty, sizeof O->Dirty);
      }
      const char *D = Differ(Why, sizeof Why);
      if (D)
      {
         printf("FAIL written over: case %u, %s\n", n, D);
         return 1;
      }
   }
   printf("ok written over\n");
   return 0;
}

// A hook found with BASIC banked out, then BASIC banked in over it: the next call runs the ROM's
// bytes (all JAMs here), not the hook
static int BankedOver(void)
{
   memset(Basic, 0x02, sizeof Basic);
   for (unsigned n = 0; n < 50; n++)
   {
      for (unsigned a = 0x200; a < 0x10000; a++) Ram[a] = (uint8_t)Rand();
      Zp Z = RandomZp();
      const uint16_t At = (uint16_t)(0xa000 + Below(0x1f00));
      Emit(Cc65Rt_Ldeaxysp, At, &Z, 0);
      Ram[Z.Sp] = 0x00;
      Ram[(uint8_t)(Z.Sp + 1)] = 0x60;
      // JSR At / JAM / LDA #$37 / STA $01 / JSR At / JAM
      const uint8_t Code[] = { 0x20, (uint8_t)At, (uint8_t)(At >> 8), 0x02, 0xa9, 0x37, 0x85, 0x01,
                               0x20, (uint8_t)At, (uint8_t)(At >> 8), 0x02 };
      memcpy(&Ram[0x400], Code, sizeof Code);
      BasicEmuInit(Ram, Basic, Kernal, NULL, 0);
      Cpu6502Write(1, 0x36);
      Cpu6502 Cpu;
      memset(&Cpu, 0, sizeof Cpu);
      Cpu.S = 0xff;
      Cpu.P = CPU6502_U;
      Cpu.Y = 7;
      Cpu.PC = 0x400;
      if (Cpu6502Run(&Cpu, 100000) != Cpu6502_Jam || Cpu.PC != 0x403 || Cc65Rt.Calls[Cc65Rt_Ldeaxysp] != 1)
      {
         printf("FAIL banked over: case %u, the first call was not hooked\n", n);
         return 1;
      }
      Cpu.PC++;
      if (Cpu6502Run(&Cpu, Cpu.Cycles + 100000) != Cpu6502_Jam || Cpu.PC != At)
      {
         printf("FAIL banked over: case %u, the second call stopped at $%04x, not the ROM's JAM at $%04x\n", n, Cpu.PC, At);
         return 1;
      }
   }
   memset(Basic, 0, sizeof Basic);
   printf("ok banked over\n");
   return 0;
}

int main(int argc, char **argv)
{
   const unsigned Cases = argc > 1 ? (unsigned)atoi(argv[1]) : 3000;
   int Failed = 0;
   for (unsigned Id = Cc65Rt_Decsp4; Id < Cc65Rt_Count; Id++) Failed += Routine(Id, Cases);
   Failed += WrittenOver();
   Failed += BankedOver();
   return Failed;
}
