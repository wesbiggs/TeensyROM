// SPDX-License-Identifier: MIT
// cpu6502_cache_harness SEED COUNT: runs COUNT random programs, from seeds SEED on, on
// Cpu6502.h, and prints the CPU after every Run and a checksum of memory at the end of each.
// Built with CPU6502_RUN_CACHE and without, the two must print the same.
//
// A program is mostly instructions the cache holds, some it does not, stores into its own code
// and to the banking port, and indirect jumps. It runs in slices of 1 to 400 cycles, each with
// the IRQ line held or not and sometimes an NMI, until it stops or has run its cycles. $01 bit 0
// banks $A000-$BFFF between RAM and a ROM, as the C64's port does; $D000-$DFFF is I/O, which
// Cpu6502Code and Cpu6502Page leave to Cpu6502Read.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../BasicAccel/Cpu6502.h"

static uint8_t Ram[0x10000], Rom[0x2000];
static bool Irq, Nmi;
static uint32_t Rng;
#ifdef CPU6502_RUN_CACHE
static Cpu6502Cache Cache;
#endif

static uint32_t Next(void)
{
   Rng ^= Rng << 13;
   Rng ^= Rng >> 17;
   Rng ^= Rng << 5;
   return Rng;
}

static inline const uint8_t *Cpu6502Page(unsigned Page)
{
   if (Page >= 0xd0 && Page < 0xe0) return NULL;
   if (Page >= 0xa0 && Page < 0xc0 && (Ram[1] & 1)) return &Rom[(Page - 0xa0) << 8];
   return &Ram[Page << 8];
}

static inline uint8_t Cpu6502Read(uint16_t Addr)
{
   const uint8_t *Page = Cpu6502Page(Addr >> 8);
   return Page ? Page[Addr & 0xff] : (uint8_t)(Addr ^ 0x5a);
}

static inline const uint8_t *Cpu6502Code(uint16_t PC)
{
   if ((PC & 0xff) > 0xfd) return NULL;
   const uint8_t *Page = Cpu6502Page(PC >> 8);
   return Page ? &Page[PC & 0xff] : NULL;
}

static inline void Cpu6502Write(uint16_t Addr, uint8_t Value)
{
   if (Addr >= 0xd000 && Addr < 0xe000) return;
   const bool Banking = Addr == 1 && ((Ram[1] ^ Value) & 1);
   Ram[Addr] = Value;
#ifdef CPU6502_RUN_CACHE
   Cpu6502CacheWrote(Addr);
   if (Banking) Cpu6502CacheRemapped();
#else
   (void)Banking;
#endif
}

static inline void Cpu6502Modify(uint16_t Addr, uint8_t Old, uint8_t New)
{
   (void)Old;
   Cpu6502Write(Addr, New);
}

static inline bool Cpu6502IrqLine(void) { return Irq; }

static inline bool Cpu6502TakeNmi(void)
{
   bool Was = Nmi;
   Nmi = false;
   return Was;
}

#ifdef CPU6502_RUN_CACHE
static inline Cpu6502Cache *Cpu6502CacheOf(void) { return &Cache; }
static inline bool Cpu6502PageIsRam(unsigned Page) { return Cpu6502Page(Page) == &Ram[Page << 8]; }
#endif

// Opcodes the cache holds, and a few it does not, which end a block
static const uint8_t Held[] = {
   0x01, 0x05, 0x09, 0x0d, 0x11, 0x15, 0x19, 0x1d, 0x21, 0x25, 0x29, 0x2d, 0x31, 0x35, 0x39, 0x3d,
   0x41, 0x45, 0x49, 0x4d, 0x51, 0x55, 0x59, 0x5d, 0x61, 0x65, 0x69, 0x6d, 0x71, 0x75, 0x79, 0x7d,
   0x81, 0x85, 0x8d, 0x91, 0x95, 0x99, 0x9d, 0xa1, 0xa5, 0xa9, 0xad, 0xb1, 0xb5, 0xb9, 0xbd,
   0xc1, 0xc5, 0xc9, 0xcd, 0xd1, 0xd5, 0xd9, 0xdd, 0xe1, 0xe5, 0xe9, 0xed, 0xf1, 0xf5, 0xf9, 0xfd,
   0x06, 0x0e, 0x16, 0x1e, 0x26, 0x2e, 0x36, 0x3e, 0x46, 0x4e, 0x56, 0x5e, 0x66, 0x6e, 0x76, 0x7e,
   0xc6, 0xce, 0xd6, 0xde, 0xe6, 0xee, 0xf6, 0xfe, 0x0a, 0x2a, 0x4a, 0x6a,
   0x86, 0x8e, 0x96, 0x84, 0x8c, 0x94, 0xa2, 0xa6, 0xae, 0xb6, 0xbe, 0xa0, 0xa4, 0xac, 0xb4, 0xbc,
   0xe0, 0xe4, 0xec, 0xc0, 0xc4, 0xcc, 0x24, 0x2c,
   0x10, 0x30, 0x50, 0x70, 0x90, 0xb0, 0xd0, 0xf0, 0x10, 0x30, 0x50, 0x70, 0x90, 0xb0, 0xd0, 0xf0,
   0x4c, 0x4c, 0x20, 0x20, 0x60, 0x6c,
   0xaa, 0xa8, 0x8a, 0x98, 0xba, 0x9a, 0xe8, 0xc8, 0xca, 0x88, 0x18, 0x38, 0xb8, 0xd8, 0xf8, 0xea,
   0x48, 0x08, 0x68,
   0x58, 0x78, 0x28, 0x40, 0x00, 0x07, 0xc7, 0xa7, 0x1a, 0x80,
};

// An operand: mostly the zero page, the program's data, its own code, or the port
static uint16_t Address(uint16_t Code, unsigned CodeLen)
{
   switch (Next() % 8)
   {
      case 0: return (uint16_t)(Next() & 0xff);
      case 1: return (uint16_t)(0x0200 + (Next() & 0x1ff));
      case 2: return (uint16_t)(Code + Next() % CodeLen);
      case 3: return (uint16_t)(Next() & 1);
      case 4: return (uint16_t)(0xa000 + (Next() & 0x3ff));
      case 5: return (uint16_t)(0xd000 + (Next() & 0xff));
      case 6: return (uint16_t)(0x00f0 + (Next() & 0x1f));  // near the zero page's end, so it wraps
      default: return (uint16_t)Next();
   }
}

static void Program(uint16_t Code, unsigned CodeLen)
{
   for (unsigned i = 0; i < 0x10000; i++) Ram[i] = (uint8_t)Next();
   for (unsigned i = 0; i < sizeof Rom; i++) Rom[i] = (uint8_t)Next();
   Ram[0] = 0x2f;
   Ram[1] = (uint8_t)(Next() & 1);
   // pointers in the zero page into the same places
   for (unsigned z = 0; z < 0x100; z += 2)
   {
      const uint16_t To = Address(Code, CodeLen);
      if (z >= 2) Ram[z] = (uint8_t)To;
      Ram[(z + 1) & 0xff] = (uint8_t)(To >> 8);
   }
   for (uint8_t *At = &Ram[Code], *End = &Ram[Code + CodeLen]; At < End - 4;)
   {
      if (Next() % 24 == 0)
      {
         // a flip of the bank the code may be running in, by each kind of zero-page write
         static const uint8_t Flips[][4] = {
            { 0xa2, 0x02, 0x95, 0xff }, { 0xa0, 0x02, 0x96, 0xff }, { 0xa2, 0x02, 0x94, 0xff }, { 0xa2, 0x02, 0xf6, 0xff },
            { 0xe6, 0x01, 0xea, 0xea }, { 0x85, 0x01, 0xea, 0xea }, { 0x86, 0x01, 0xea, 0xea }, { 0x46, 0x01, 0xea, 0xea },
         };
         memcpy(At, Flips[Next() % 8], 4);
         At += 4;
         continue;
      }
      const uint8_t Op = Held[Next() % sizeof Held];
      *At++ = Op;
      const bool Branch = (Op & 0x1f) == 0x10;
      const bool Abs = (Op & 0x0c) == 0x0c || ((Op & 0x1f) == 0x19) || Op == 0x20 || Op == 0xbe || Op == 0xbc;
      const bool One = !Abs && (Op & 0x0f) != 0x08 && (Op & 0x0f) != 0x0a && Op != 0x00 && Op != 0x40 && Op != 0x60;
      if (Branch) *At++ = (uint8_t)((Next() % 3) ? (int8_t)(Next() % 24) - 12 : (int8_t)Next());
      else if (Op == 0x4c || Op == 0x20)
      {
         const uint16_t To = (Next() % 8) ? (uint16_t)(Code + Next() % CodeLen) : Address(Code, CodeLen);
         *At++ = (uint8_t)To;
         *At++ = (uint8_t)(To >> 8);
      }
      else if (Abs)
      {
         const uint16_t To = Address(Code, CodeLen);
         *At++ = (uint8_t)To;
         *At++ = (uint8_t)(To >> 8);
      }
      else if (One) *At++ = (Next() % 4) ? (uint8_t)Address(Code, CodeLen) : (uint8_t)Next();
   }
   // the ROM under the code mostly the same, so a flip goes on into code that differs
   for (unsigned i = 0; i < sizeof Rom; i++)
      if (Next() % 8) Rom[i] = Ram[0xa000 + i];
   // the vectors into the code too
   for (unsigned v = 0xfffa; v < 0x10000; v += 2)
   {
      const uint16_t To = (uint16_t)(Code + Next() % CodeLen);
      Ram[v] = (uint8_t)To;
      Ram[v + 1] = (uint8_t)(To >> 8);
   }
}

int main(int argc, char **argv)
{
   if (argc != 3) return 2;
   const unsigned First = (unsigned)strtoul(argv[1], NULL, 0), Count = (unsigned)strtoul(argv[2], NULL, 0);
   for (unsigned Seed = First; Seed < First + Count; Seed++)
   {
      Rng = Seed * 2654435761u | 1;
      const uint16_t Code = (uint16_t)((Next() % 3 == 0) ? 0xa000 + (Next() & 0x1f00) : 0x0400 + (Next() % 0x60) * 0x100);
      const unsigned CodeLen = 0x40 + Next() % 0x400;
      Program(Code, CodeLen);
#ifdef CPU6502_RUN_CACHE
      Cpu6502CacheReset(&Cache);
#endif
      Cpu6502 Cpu;
      memset(&Cpu, 0, sizeof Cpu);
      Cpu.PC = Code;
      Cpu.S = 0xff;
      Cpu.P = (uint8_t)(0x24 | (Next() & 0xcb));
      Cpu6502Stop Stop = Cpu6502_Budget;
      for (unsigned Slice = 0; Slice < 3000 && Stop == Cpu6502_Budget; Slice++)
      {
         Irq = Next() % 4 == 0;
         Nmi = Next() % 32 == 0;
         Stop = Cpu6502Run(&Cpu, Cpu.Cycles + 1 + Next() % 400);
         printf("%u %u %04x %02x %02x %02x %02x %02x %llu %llu\n", Seed, (unsigned)Stop, Cpu.PC, Cpu.A, Cpu.X, Cpu.Y,
                Cpu.S, Cpu.P, (unsigned long long)Cpu.Cycles, (unsigned long long)Cpu.Instructions);
         if (Stop != Cpu6502_Budget && Next() % 2)
         {
            // past the stop, as a caller that handled it would go on
            Cpu.PC++;
            Stop = Cpu6502_Budget;
         }
      }
      uint32_t Sum = 2166136261u;
      for (unsigned i = 0; i < 0x10000; i++) Sum = (Sum ^ Ram[i]) * 16777619u;
      printf("%u ram %08x\n", Seed, Sum);
#ifdef CPU6502_RUN_CACHE
      fprintf(stderr, "%u ran %llu decodes %u rewrites %u\n", Seed, (unsigned long long)Cache.Ran, Cache.Decodes, Cache.Rewrites);
#endif
   }
   return 0;
}
