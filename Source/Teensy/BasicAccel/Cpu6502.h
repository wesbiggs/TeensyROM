// SPDX-License-Identifier: MIT
//
// An NMOS 6502 for running C64 code on the Teensy, without the C64's timing: each instruction
// runs whole, and the cycles it would take on the real part are counted, not waited for.
//
// The file that includes this one defines the bus, before or after the include:
//
//   static inline uint8_t Cpu6502Read(uint16_t Addr);
//   static inline void Cpu6502Write(uint16_t Addr, uint8_t Value);
//   static inline void Cpu6502Modify(uint16_t Addr, uint8_t Old, uint8_t New);
//   static inline bool Cpu6502IrqLine(void);   // true while something holds IRQ low
//   static inline bool Cpu6502TakeNmi(void);   // true once per NMI edge
//   static inline const uint8_t *Cpu6502Code(uint16_t PC);
//
// Cpu6502Code gives the bytes at PC, PC+1 and PC+2 as plain memory, which the instruction there
// reads as its opcode and operands without a Cpu6502Read each, or NULL where any of them must go
// through Cpu6502Read.
//
// Both are asked between instructions, live: an IRQ handler that acknowledges its source drops
// the line before its RTI.
//
// Cpu6502Modify is the write of a read-modify-write instruction (ASL, LSR, ROL, ROR, INC, DEC on
// memory). The NMOS part writes Old back first and New on the next cycle; on I/O that is
// visible (`INC $D019` acknowledges a VIC interrupt by it), on RAM it is not.
//
// Every operand is read once: the real part's dummy reads (an indexed access that crosses a page
// reads the unfixed address first) do not happen. The 151 documented opcodes run, and so do the
// undocumented ones whose NMOS behavior is known (as VICE models it): SLO, RLA, SRE, RRA, SAX,
// LAX, DCP, ISC, ANC, ALR, ARR, SBX, SBC #, LAS, the NOPs, and SHA, SHX, SHY and TAS, whose
// "AND the address's high byte plus one" only goes wrong on the real part when DMA lands in
// their fourth cycle, which here it never does. The twelve JAM opcodes stop the run with PC on
// them, which is how a caller patches in its own routines; ANE ($8B) and LXA ($AB), whose result
// differs from one chip to the next, stop it the same way, as Cpu6502_Undefined.
//
// Decimal mode follows the NMOS flags, as tools/lib/mos6502.mjs does, which the test checks
// this against.
#ifndef CPU6502_H
#define CPU6502_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Where the code goes. The firmware defines it as FLASHMEM: none of this runs on the PHI2 path.
// The helpers are always inlined: one the compiler declined would land, on the Teensy, in ITCM.
#ifndef CPU6502_FN
#define CPU6502_FN
#endif
// Cpu6502Exec, a second copy of the whole opcode switch for a rarely taken path, can go elsewhere
#ifndef CPU6502_EXEC_FN
#define CPU6502_EXEC_FN CPU6502_FN
#endif
// Cpu6502Undoc, the undocumented opcodes, which BASIC and the KERNAL never run, likewise
#ifndef CPU6502_UNDOC_FN
#define CPU6502_UNDOC_FN CPU6502_FN
#endif
#define CPU6502_INLINE static inline __attribute__((always_inline))

#define CPU6502_C 0x01
#define CPU6502_Z 0x02
#define CPU6502_I 0x04
#define CPU6502_D 0x08
#define CPU6502_B 0x10
#define CPU6502_U 0x20
#define CPU6502_V 0x40
#define CPU6502_N 0x80

typedef struct {
   uint16_t PC;
   uint8_t A, X, Y, S;
   uint8_t P;              // B is never held here, only pushed; U always reads set
   uint64_t Cycles;        // what the instructions run so far take on a real 6502
   uint64_t Instructions;
} Cpu6502;

typedef enum {
   Cpu6502_Budget,     // Cycles reached the limit
   Cpu6502_Jam,        // PC is on a JAM opcode ($02, $12, ... $F2)
   Cpu6502_Undefined,  // PC is on ANE or LXA, whose result differs between chips
} Cpu6502Stop;

CPU6502_INLINE uint8_t Cpu6502Read(uint16_t Addr);
CPU6502_INLINE void Cpu6502Write(uint16_t Addr, uint8_t Value);
CPU6502_INLINE void Cpu6502Modify(uint16_t Addr, uint8_t Old, uint8_t New);
CPU6502_INLINE bool Cpu6502IrqLine(void);
CPU6502_INLINE bool Cpu6502TakeNmi(void);
CPU6502_INLINE const uint8_t *Cpu6502Code(uint16_t PC);

// An includer whose zero page and stack are always plain RAM, as a C64's are with no cartridge,
// defines CPU6502_LOW_RAM and Cpu6502LowRam, that RAM from $0000, which holds what $00 and $01
// read: the run cache then reads them there, without Cpu6502Read's map.
#ifdef CPU6502_LOW_RAM
CPU6502_INLINE uint8_t *Cpu6502LowRam(void);
#define CPU6502_READ_LOW(a) (Cpu6502LowRam()[(a)])
#else
#define CPU6502_READ_LOW(a) Cpu6502Read(a)
#endif

#define CPU6502_VECTOR_NMI   0xfffa
#define CPU6502_VECTOR_RESET 0xfffc
#define CPU6502_VECTOR_IRQ   0xfffe

CPU6502_INLINE uint16_t Cpu6502Read16(uint16_t Addr)
{
   return Cpu6502Read(Addr) | Cpu6502Read((uint16_t)(Addr + 1)) << 8;
}

CPU6502_INLINE void Cpu6502Reset(Cpu6502 *Cpu)
{
   Cpu->S = 0xfd;
   Cpu->P = CPU6502_U | CPU6502_I;
   Cpu->PC = Cpu6502Read16(CPU6502_VECTOR_RESET);
}

CPU6502_INLINE void Cpu6502Push(Cpu6502 *R, uint8_t Value)
{
   Cpu6502Write(0x100 | R->S, Value);
   R->S--;
}

CPU6502_INLINE uint8_t Cpu6502Pull(Cpu6502 *R)
{
   R->S++;
   return CPU6502_READ_LOW(0x100 | R->S);
}

// Its 7 cycles are the caller's to count, in its own counter
CPU6502_INLINE void Cpu6502Interrupt(Cpu6502 *R, uint16_t Vector, uint8_t Break)
{
   Cpu6502Push(R, R->PC >> 8);
   Cpu6502Push(R, (uint8_t)R->PC);
   Cpu6502Push(R, (R->P & ~CPU6502_B) | CPU6502_U | Break);
   R->P |= CPU6502_I;
   R->PC = Cpu6502Read16(Vector);
}

CPU6502_INLINE void Cpu6502PullPc(Cpu6502 *R)
{
   uint16_t Lo = Cpu6502Pull(R);
   R->PC = (uint16_t)((Lo | Cpu6502Pull(R) << 8) + 1);
}

// RTS, for a caller that answered a routine itself: return to whoever called it
CPU6502_INLINE void Cpu6502Rts(Cpu6502 *R)
{
   Cpu6502PullPc(R);
   R->Cycles += 6;
}

// Inside Run, Exec and Undoc, N and Z live in Nz, not in P, whose N and Z go stale: most
// instructions only store their result's byte there. N is bit 7 or 8 and Z a zero low byte, so
// all four of P's combinations fit, N with Z set (from PLP, RTI, BIT, decimal ARR) as $100.
CPU6502_INLINE uint32_t Cpu6502NzFromP(uint8_t P)
{
   return (P & CPU6502_Z ? 0u : 1u) | (uint32_t)(P & CPU6502_N) << 1;
}

CPU6502_INLINE uint8_t Cpu6502PWithNz(uint8_t P, uint32_t Nz)
{
   return (uint8_t)((P & ~(CPU6502_N | CPU6502_Z)) | (Nz & 0x180 ? CPU6502_N : 0) | (Nz & 0xff ? 0 : CPU6502_Z));
}

CPU6502_INLINE uint8_t Cpu6502SetNz(uint32_t *Nz, uint8_t V)
{
   *Nz = V;
   return V;
}

// ADC with D clear; SBC with D clear is this on the operand's complement
CPU6502_INLINE void Cpu6502AdcBinary(Cpu6502 *R, uint8_t V, uint32_t *Nz)
{
   const unsigned Sum = R->A + V + (R->P & CPU6502_C);
   const unsigned Overflow = ~(R->A ^ V) & (R->A ^ Sum) & 0x80;
   R->P = (uint8_t)((R->P & ~(CPU6502_C | CPU6502_V)) | (Sum >> 8) | (Overflow >> 1));
   R->A = Cpu6502SetNz(Nz, (uint8_t)Sum);
}

CPU6502_INLINE void Cpu6502Adc(Cpu6502 *R, uint8_t V);
CPU6502_INLINE void Cpu6502Sbc(Cpu6502 *R, uint8_t V);

static CPU6502_UNDOC_FN __attribute__((unused, noinline)) Cpu6502Stop Cpu6502Undoc(Cpu6502 *R, uint8_t Op, uint32_t *Cy, uint32_t *In, uint32_t *Nz);

// One instruction, with PC already past the opcode. Inlined into its two callers so that R, a
// local copy, stays in registers: the bus writes through uint8_t, which may alias anything.
// Its cycles and its count go to *Cy and *In, 32-bit counters the caller adds to R's; N and Z
// to *Nz (Cpu6502NzFromP). Code is Cpu6502Code at the opcode, NULL to read the operands through
// Cpu6502Read.
CPU6502_INLINE Cpu6502Stop Cpu6502Op(Cpu6502 *R, uint8_t Op, const uint8_t *Code, uint32_t *Cy, uint32_t *In, uint32_t *Nz)
{
   uint16_t Ea = 0;
   uint8_t V, T;
   unsigned Sum;

#define FETCH()    (Code ? (R->PC++, *++Code) : Cpu6502Read(R->PC++))
#define CY(n)      (*Cy += (n))
#define SETF(f, on) (R->P = (on) ? (R->P | (f)) : (R->P & ~(f)))
#define NZ(v)      Cpu6502SetNz(Nz, (uint8_t)(v))
#define CROSS(base, ea) ((((base) ^ (ea)) & 0xff00) != 0)
   // addressing: each sets Ea; the read forms add the page-cross cycle
#define A_ZP()     (Ea = FETCH())
#define A_ZPX()    (Ea = (uint8_t)(FETCH() + R->X))
#define A_ZPY()    (Ea = (uint8_t)(FETCH() + R->Y))
#define A_ABS()    (Ea = FETCH(), Ea |= FETCH() << 8)
#define A_ABSI(i, rd) do { uint16_t B_ = FETCH(); B_ |= FETCH() << 8; Ea = (uint16_t)(B_ + (i)); if ((rd) && CROSS(B_, Ea)) CY(1); } while (0)
#define A_INDX()   do { uint8_t Z_ = (uint8_t)(FETCH() + R->X); Ea = Cpu6502Read(Z_) | Cpu6502Read((uint8_t)(Z_ + 1)) << 8; } while (0)
#define A_INDY(rd) do { uint8_t Z_ = FETCH(); uint16_t B_ = Cpu6502Read(Z_) | Cpu6502Read((uint8_t)(Z_ + 1)) << 8; Ea = (uint16_t)(B_ + R->Y); if ((rd) && CROSS(B_, Ea)) CY(1); } while (0)
   // the eight ways each ALU group (ORA, AND, EOR, ADC, LDA, CMP, SBC) reaches its operand
#define GROUP1(base, OPER) \
   case base + 0x09: CY(2); V = FETCH(); OPER; break;                          \
   case base + 0x05: CY(3); A_ZP(); V = Cpu6502Read(Ea); OPER; break;          \
   case base + 0x15: CY(4); A_ZPX(); V = Cpu6502Read(Ea); OPER; break;         \
   case base + 0x0d: CY(4); A_ABS(); V = Cpu6502Read(Ea); OPER; break;         \
   case base + 0x1d: CY(4); A_ABSI(R->X, 1); V = Cpu6502Read(Ea); OPER; break; \
   case base + 0x19: CY(4); A_ABSI(R->Y, 1); V = Cpu6502Read(Ea); OPER; break; \
   case base + 0x01: CY(6); A_INDX(); V = Cpu6502Read(Ea); OPER; break;        \
   case base + 0x11: CY(5); A_INDY(1); V = Cpu6502Read(Ea); OPER; break;
   // ASL, ROL, LSR, ROR, DEC, INC on memory; base is the zero-page opcode
#define RMW(base, OPER) \
   case base + 0x00: CY(5); A_ZP(); goto Rmw_##base;                \
   case base + 0x10: CY(6); A_ZPX(); goto Rmw_##base;               \
   case base + 0x08: CY(6); A_ABS(); goto Rmw_##base;               \
   case base + 0x18: CY(7); A_ABSI(R->X, 0); goto Rmw_##base;       \
   Rmw_##base: T = Cpu6502Read(Ea); V = T; OPER; Cpu6502Modify(Ea, T, V); break;
   // the undocumented read-modify-write-then-ALU group (SLO ... ISC); base is the zero-page opcode
#define COMBO(base, OPER) \
   case base + 0x00: CY(5); A_ZP(); goto Combo_##base;              \
   case base + 0x10: CY(6); A_ZPX(); goto Combo_##base;             \
   case base + 0x08: CY(6); A_ABS(); goto Combo_##base;             \
   case base + 0x18: CY(7); A_ABSI(R->X, 0); goto Combo_##base;     \
   case base + 0x14: CY(7); A_ABSI(R->Y, 0); goto Combo_##base;     \
   case base - 0x04: CY(8); A_INDX(); goto Combo_##base;            \
   case base + 0x0c: CY(8); A_INDY(0); goto Combo_##base;           \
   Combo_##base: T = Cpu6502Read(Ea); V = T; OPER; Cpu6502Modify(Ea, T, V); break;
   // SHA, SHX, SHY, TAS: the value ANDed with the base address's high byte plus one, which also
   // becomes the high byte written to when the indexing crosses a page
#define SH_STORE(base, value) do { uint8_t W_ = (uint8_t)((value) & (((base) >> 8) + 1)); \
   if (CROSS(base, Ea)) { Ea = (uint16_t)(W_ << 8 | (Ea & 0xff)); } Cpu6502Write(Ea, W_); } while (0)
#define BRANCH(op, cond) \
   case op: CY(2); V = FETCH(); if (cond) { Ea = (uint16_t)(R->PC + (int8_t)V); CY(CROSS(R->PC, Ea) ? 2 : 1); R->PC = Ea; } break;

#define O_ORA  (R->A = NZ(R->A | V))
#define O_AND  (R->A = NZ(R->A & V))
#define O_EOR  (R->A = NZ(R->A ^ V))
#define O_LDA  (R->A = NZ(V))
#define O_CMP  (SETF(CPU6502_C, R->A >= V), (void)NZ(R->A - V))
#define O_ADC  ((R->P & CPU6502_D) ? (void)(Cpu6502Adc(R, V), *Nz = Cpu6502NzFromP(R->P)) : Cpu6502AdcBinary(R, V, Nz))
#define O_SBC  ((R->P & CPU6502_D) ? (void)(Cpu6502Sbc(R, V), *Nz = Cpu6502NzFromP(R->P)) : Cpu6502AdcBinary(R, (uint8_t)~V, Nz))
#define O_ASL  (SETF(CPU6502_C, V & 0x80), V = NZ(V << 1))
#define O_LSR  (SETF(CPU6502_C, V & 0x01), V = NZ(V >> 1))
#define O_ROL  (Sum = R->P & CPU6502_C, SETF(CPU6502_C, V & 0x80), V = NZ(V << 1 | Sum))
#define O_ROR  (Sum = R->P & CPU6502_C, SETF(CPU6502_C, V & 0x01), V = NZ(V >> 1 | Sum << 7))
#define O_DEC  (V = NZ(V - 1))
#define O_INC  (V = NZ(V + 1))

   switch (Op)
   {
      GROUP1(0x00, O_ORA)
      GROUP1(0x20, O_AND)
      GROUP1(0x40, O_EOR)
      GROUP1(0x60, O_ADC)
      GROUP1(0xa0, O_LDA)
      GROUP1(0xc0, O_CMP)
      GROUP1(0xe0, O_SBC)

      RMW(0x06, O_ASL)
      RMW(0x26, O_ROL)
      RMW(0x46, O_LSR)
      RMW(0x66, O_ROR)
      RMW(0xc6, O_DEC)
      RMW(0xe6, O_INC)
      case 0x0a: CY(2); V = R->A; O_ASL; R->A = V; break;
      case 0x2a: CY(2); V = R->A; O_ROL; R->A = V; break;
      case 0x4a: CY(2); V = R->A; O_LSR; R->A = V; break;
      case 0x6a: CY(2); V = R->A; O_ROR; R->A = V; break;

      // STA has no immediate form; $89 is undocumented
      case 0x85: CY(3); A_ZP(); Cpu6502Write(Ea, R->A); break;
      case 0x95: CY(4); A_ZPX(); Cpu6502Write(Ea, R->A); break;
      case 0x8d: CY(4); A_ABS(); Cpu6502Write(Ea, R->A); break;
      case 0x9d: CY(5); A_ABSI(R->X, 0); Cpu6502Write(Ea, R->A); break;
      case 0x99: CY(5); A_ABSI(R->Y, 0); Cpu6502Write(Ea, R->A); break;
      case 0x81: CY(6); A_INDX(); Cpu6502Write(Ea, R->A); break;
      case 0x91: CY(6); A_INDY(0); Cpu6502Write(Ea, R->A); break;
      case 0x86: CY(3); A_ZP(); Cpu6502Write(Ea, R->X); break;
      case 0x96: CY(4); A_ZPY(); Cpu6502Write(Ea, R->X); break;
      case 0x8e: CY(4); A_ABS(); Cpu6502Write(Ea, R->X); break;
      case 0x84: CY(3); A_ZP(); Cpu6502Write(Ea, R->Y); break;
      case 0x94: CY(4); A_ZPX(); Cpu6502Write(Ea, R->Y); break;
      case 0x8c: CY(4); A_ABS(); Cpu6502Write(Ea, R->Y); break;

      case 0xa2: CY(2); R->X = NZ(FETCH()); break;
      case 0xa6: CY(3); A_ZP(); R->X = NZ(Cpu6502Read(Ea)); break;
      case 0xb6: CY(4); A_ZPY(); R->X = NZ(Cpu6502Read(Ea)); break;
      case 0xae: CY(4); A_ABS(); R->X = NZ(Cpu6502Read(Ea)); break;
      case 0xbe: CY(4); A_ABSI(R->Y, 1); R->X = NZ(Cpu6502Read(Ea)); break;
      case 0xa0: CY(2); R->Y = NZ(FETCH()); break;
      case 0xa4: CY(3); A_ZP(); R->Y = NZ(Cpu6502Read(Ea)); break;
      case 0xb4: CY(4); A_ZPX(); R->Y = NZ(Cpu6502Read(Ea)); break;
      case 0xac: CY(4); A_ABS(); R->Y = NZ(Cpu6502Read(Ea)); break;
      case 0xbc: CY(4); A_ABSI(R->X, 1); R->Y = NZ(Cpu6502Read(Ea)); break;

      case 0xe0: CY(2); V = FETCH(); goto Cpx;
      case 0xe4: CY(3); A_ZP(); V = Cpu6502Read(Ea); goto Cpx;
      case 0xec: CY(4); A_ABS(); V = Cpu6502Read(Ea);
      Cpx: SETF(CPU6502_C, R->X >= V); (void)NZ(R->X - V); break;
      case 0xc0: CY(2); V = FETCH(); goto Cpy;
      case 0xc4: CY(3); A_ZP(); V = Cpu6502Read(Ea); goto Cpy;
      case 0xcc: CY(4); A_ABS(); V = Cpu6502Read(Ea);
      Cpy: SETF(CPU6502_C, R->Y >= V); (void)NZ(R->Y - V); break;

      case 0x24: CY(3); A_ZP(); goto Bit;
      case 0x2c: CY(4); A_ABS();
      Bit: V = Cpu6502Read(Ea); R->P = (R->P & ~CPU6502_V) | (V & CPU6502_V); *Nz = (R->A & V) | (V & 0x80u) << 1; break;

      BRANCH(0x10, !(*Nz & 0x180))
      BRANCH(0x30, *Nz & 0x180)
      BRANCH(0x50, !(R->P & CPU6502_V))
      BRANCH(0x70, R->P & CPU6502_V)
      BRANCH(0x90, !(R->P & CPU6502_C))
      BRANCH(0xb0, R->P & CPU6502_C)
      BRANCH(0xd0, (uint8_t)*Nz)
      BRANCH(0xf0, !(uint8_t)*Nz)

      case 0x4c: CY(3); A_ABS(); R->PC = Ea; break;
      case 0x6c: CY(5); A_ABS();  // the NMOS part does not carry into the pointer's high byte
         R->PC = Cpu6502Read(Ea) | Cpu6502Read((Ea & 0xff00) | (uint8_t)(Ea + 1)) << 8; break;
      case 0x20: CY(6); A_ABS(); R->PC--; Cpu6502Push(R, R->PC >> 8); Cpu6502Push(R, (uint8_t)R->PC); R->PC = Ea; break;
      case 0x60: CY(6); Cpu6502PullPc(R); break;
      case 0x40: CY(6); R->P = Cpu6502Pull(R) | CPU6502_U; R->P &= ~CPU6502_B; *Nz = Cpu6502NzFromP(R->P);
         Ea = Cpu6502Pull(R); R->PC = Ea | Cpu6502Pull(R) << 8; break;
      case 0x00: CY(7); R->PC++; R->P = Cpu6502PWithNz(R->P, *Nz); Cpu6502Interrupt(R, CPU6502_VECTOR_IRQ, CPU6502_B); break;

      case 0x48: CY(3); Cpu6502Push(R, R->A); break;
      case 0x08: CY(3); Cpu6502Push(R, Cpu6502PWithNz(R->P, *Nz) | CPU6502_B | CPU6502_U); break;
      case 0x68: CY(4); R->A = NZ(Cpu6502Pull(R)); break;
      case 0x28: CY(4); R->P = (Cpu6502Pull(R) & ~CPU6502_B) | CPU6502_U; *Nz = Cpu6502NzFromP(R->P); break;

      case 0xaa: CY(2); R->X = NZ(R->A); break;
      case 0xa8: CY(2); R->Y = NZ(R->A); break;
      case 0x8a: CY(2); R->A = NZ(R->X); break;
      case 0x98: CY(2); R->A = NZ(R->Y); break;
      case 0xba: CY(2); R->X = NZ(R->S); break;
      case 0x9a: CY(2); R->S = R->X; break;
      case 0xe8: CY(2); R->X = NZ(R->X + 1); break;
      case 0xc8: CY(2); R->Y = NZ(R->Y + 1); break;
      case 0xca: CY(2); R->X = NZ(R->X - 1); break;
      case 0x88: CY(2); R->Y = NZ(R->Y - 1); break;

      case 0x18: CY(2); R->P &= ~CPU6502_C; break;
      case 0x38: CY(2); R->P |= CPU6502_C; break;
      case 0x58: CY(2); R->P &= ~CPU6502_I; break;
      case 0x78: CY(2); R->P |= CPU6502_I; break;
      case 0xb8: CY(2); R->P &= ~CPU6502_V; break;
      case 0xd8: CY(2); R->P &= ~CPU6502_D; break;
      case 0xf8: CY(2); R->P |= CPU6502_D; break;
      case 0xea: CY(2); break;

      case 0x02: case 0x12: case 0x22: case 0x32: case 0x42: case 0x52:
      case 0x62: case 0x72: case 0x92: case 0xb2: case 0xd2: case 0xf2:
         return Cpu6502_Jam;
      default:   // out of line: inlined, the undocumented opcodes add 11 KB to Cpu6502Run
      {
         Cpu6502 U = *R;   // copies, so no address of Run's escapes and its state stays in registers
         uint32_t UCy = 0, UIn = 0, UNz = *Nz;
         Cpu6502Stop Stop = Cpu6502Undoc(&U, Op, &UCy, &UIn, &UNz);
         *R = U;
         *Nz = UNz;
         *Cy += UCy;
         *In += UIn;
         return Stop;
      }
   }
   (*In)++;
   return Cpu6502_Budget;
}

// The undocumented opcodes but the JAMs, ANE and LXA: Cpu6502Op's switch, continued
static CPU6502_UNDOC_FN __attribute__((unused, noinline)) Cpu6502Stop Cpu6502Undoc(Cpu6502 *R, uint8_t Op, uint32_t *Cy, uint32_t *In, uint32_t *Nz)
{
   const uint8_t *Code = NULL;
   uint16_t Ea = 0;
   uint8_t V, T;
   unsigned Sum;

   switch (Op)
   {
      COMBO(0x07, (O_ASL, R->A = NZ(R->A | V)))              // SLO
      COMBO(0x27, (O_ROL, R->A = NZ(R->A & V)))              // RLA
      COMBO(0x47, (O_LSR, R->A = NZ(R->A ^ V)))              // SRE
      COMBO(0x67, (O_ROR, O_ADC))                            // RRA
      COMBO(0xc7, (V = (uint8_t)(V - 1), O_CMP))             // DCP
      COMBO(0xe7, (V = (uint8_t)(V + 1), O_SBC))             // ISC

      // SAX
      case 0x87: CY(3); A_ZP(); Cpu6502Write(Ea, R->A & R->X); break;
      case 0x97: CY(4); A_ZPY(); Cpu6502Write(Ea, R->A & R->X); break;
      case 0x8f: CY(4); A_ABS(); Cpu6502Write(Ea, R->A & R->X); break;
      case 0x83: CY(6); A_INDX(); Cpu6502Write(Ea, R->A & R->X); break;
      // LAX
      case 0xa7: CY(3); A_ZP(); goto Lax;
      case 0xb7: CY(4); A_ZPY(); goto Lax;
      case 0xaf: CY(4); A_ABS(); goto Lax;
      case 0xbf: CY(4); A_ABSI(R->Y, 1); goto Lax;
      case 0xa3: CY(6); A_INDX(); goto Lax;
      case 0xb3: CY(5); A_INDY(1);
      Lax: R->A = R->X = NZ(Cpu6502Read(Ea)); break;
      // LAS
      case 0xbb: CY(4); A_ABSI(R->Y, 1); R->A = R->X = R->S = NZ(Cpu6502Read(Ea) & R->S); break;

      case 0x0b: case 0x2b: CY(2); V = FETCH(); O_AND; SETF(CPU6502_C, R->A & 0x80); break;  // ANC
      case 0x4b: CY(2); V = FETCH(); V &= R->A; O_LSR; R->A = V; break;                         // ALR
      case 0x6b: CY(2); V = (uint8_t)(R->A & FETCH()); goto Arr;                                // ARR
      case 0xcb: CY(2); V = FETCH(); T = R->A & R->X;                                           // SBX
         SETF(CPU6502_C, T >= V); R->X = NZ(T - V); break;
      case 0xeb: CY(2); V = FETCH(); O_SBC; break;                                              // SBC #

      // SHA, SHX, SHY, TAS
      case 0x93: CY(6); { uint8_t Z_ = FETCH(); uint16_t B_ = Cpu6502Read(Z_) | Cpu6502Read((uint8_t)(Z_ + 1)) << 8;
         Ea = (uint16_t)(B_ + R->Y); SH_STORE(B_, R->A & R->X); } break;
      case 0x9f: CY(5); A_ABS(); { uint16_t B_ = Ea; Ea = (uint16_t)(B_ + R->Y); SH_STORE(B_, R->A & R->X); } break;
      case 0x9e: CY(5); A_ABS(); { uint16_t B_ = Ea; Ea = (uint16_t)(B_ + R->Y); SH_STORE(B_, R->X); } break;
      case 0x9c: CY(5); A_ABS(); { uint16_t B_ = Ea; Ea = (uint16_t)(B_ + R->X); SH_STORE(B_, R->Y); } break;
      case 0x9b: CY(5); A_ABS(); { uint16_t B_ = Ea; Ea = (uint16_t)(B_ + R->Y); R->S = R->A & R->X; SH_STORE(B_, R->S); } break;

      // the NOPs: the forms with an address read it, as the real part does
      case 0x1a: case 0x3a: case 0x5a: case 0x7a: case 0xda: case 0xfa: CY(2); break;
      case 0x80: case 0x82: case 0x89: case 0xc2: case 0xe2: CY(2); R->PC++; break;
      case 0x04: case 0x44: case 0x64: CY(3); A_ZP(); (void)Cpu6502Read(Ea); break;
      case 0x14: case 0x34: case 0x54: case 0x74: case 0xd4: case 0xf4: CY(4); A_ZPX(); (void)Cpu6502Read(Ea); break;
      case 0x0c: CY(4); A_ABS(); (void)Cpu6502Read(Ea); break;
      case 0x1c: case 0x3c: case 0x5c: case 0x7c: case 0xdc: case 0xfc: CY(4); A_ABSI(R->X, 1); (void)Cpu6502Read(Ea); break;

      default:
         return Cpu6502_Undefined;
   }
   (*In)++;
   return Cpu6502_Budget;

   // ARR: AND, then ROR A, with the flags from neither (VICE's arr(), the NMOS part's)
Arr:
   T = (uint8_t)(V >> 1 | (R->P & CPU6502_C) << 7);
   if (!(R->P & CPU6502_D))
   {
      R->A = NZ(T);
      SETF(CPU6502_C, T & 0x40);
      SETF(CPU6502_V, (T ^ T << 1) & 0x40);
      (*In)++;
      return Cpu6502_Budget;
   }
   *Nz = (T ? 1u : 0u) | (R->P & CPU6502_C ? 0x100u : 0u);
   SETF(CPU6502_V, (T ^ V) & 0x40);
   if ((V & 0x0f) + (V & 0x01) > 0x05) T = (uint8_t)((T & 0xf0) | ((T + 0x06) & 0x0f));
   SETF(CPU6502_C, (V & 0xf0) + (V & 0x10) > 0x50);
   if (R->P & CPU6502_C) T = (uint8_t)((T & 0x0f) | ((T + 0x60) & 0xf0));
   R->A = T;
   (*In)++;
   return Cpu6502_Budget;

#undef FETCH
#undef CY
#undef SETF
#undef NZ
#undef CROSS
#undef A_ZP
#undef A_ZPX
#undef A_ZPY
#undef A_ABS
#undef A_ABSI
#undef A_INDX
#undef A_INDY
#undef GROUP1
#undef RMW
#undef BRANCH
#undef COMBO
#undef SH_STORE
#undef O_ORA
#undef O_AND
#undef O_EOR
#undef O_LDA
#undef O_CMP
#undef O_ADC
#undef O_SBC
#undef O_ASL
#undef O_LSR
#undef O_ROL
#undef O_ROR
#undef O_DEC
#undef O_INC
}

// https://www.6502.org/tutorials/decimal_mode.html appendix A, the NMOS flags
CPU6502_INLINE void Cpu6502Adc(Cpu6502 *R, uint8_t V)
{
   unsigned Carry = R->P & CPU6502_C;
   unsigned Binary = R->A + V + Carry;
   R->P &= ~(CPU6502_C | CPU6502_Z | CPU6502_V | CPU6502_N);
   if ((Binary & 0xff) == 0) R->P |= CPU6502_Z;
   if (!(R->P & CPU6502_D))
   {
      if (Binary > 0xff) R->P |= CPU6502_C;
      if (~(R->A ^ V) & (R->A ^ Binary) & 0x80) R->P |= CPU6502_V;
      R->P |= Binary & 0x80;
      R->A = (uint8_t)Binary;
      return;
   }
   int Low = (R->A & 0x0f) + (V & 0x0f) + Carry;
   if (Low >= 0x0a) Low = ((Low + 0x06) & 0x0f) + 0x10;
   int Total = (R->A & 0xf0) + (V & 0xf0) + Low;
   int Signed = (int8_t)(R->A & 0xf0) + (int8_t)(V & 0xf0) + Low;
   R->P |= Total & 0x80;
   if (Signed < -128 || Signed > 127) R->P |= CPU6502_V;
   if (Total >= 0xa0) Total += 0x60;
   if (Total >= 0x100) R->P |= CPU6502_C;
   R->A = (uint8_t)Total;
}

CPU6502_INLINE void Cpu6502Sbc(Cpu6502 *R, uint8_t V)
{
   int Borrow = 1 - (R->P & CPU6502_C);
   int Binary = R->A - V - Borrow;
   R->P &= ~(CPU6502_C | CPU6502_Z | CPU6502_V | CPU6502_N);
   if (Binary >= 0) R->P |= CPU6502_C;
   if ((R->A ^ V) & (R->A ^ Binary) & 0x80) R->P |= CPU6502_V;
   if ((Binary & 0xff) == 0) R->P |= CPU6502_Z;
   R->P |= Binary & 0x80;
   if (!(R->P & CPU6502_D))
   {
      R->A = (uint8_t)Binary;
      return;
   }
   int Low = (R->A & 0x0f) - (V & 0x0f) - Borrow;
   if (Low < 0) Low = ((Low - 0x06) & 0x0f) - 0x10;
   int Difference = (R->A & 0xf0) - (V & 0xf0) + Low;
   if (Difference < 0) Difference -= 0x60;
   R->A = (uint8_t)Difference;
}

#ifdef CPU6502_RUN_CACHE
// ---- the run cache ----
//
// Code a run reaches again and again is decoded once into a block, a list of Cpu6502Uop, and
// Cpu6502Run steps through the list instead of fetching, decoding and checking for interrupts
// before every instruction. A block is a straight run from its first PC: up to
// CPU6502_BLOCK_UOPS - 1 instructions on at most two pages, through JMP and JSR to their targets,
// each conditional branch an exit. It ends before anything it does not hold (an instruction that
// changes I, BRK, RTI, the JAMs, the undocumented opcodes, (zp,X)), and at RTS or JMP ().
//
// The includer, besides the bus, defines:
//
//   static inline Cpu6502Cache *Cpu6502CacheOf(void);
//   static inline const uint8_t *Cpu6502Page(unsigned Page);   // Cpu6502Code's page, or NULL
//   static inline bool Cpu6502PageIsRam(unsigned Page);        // that page can change
//
// and calls Cpu6502CacheWrote(Addr) after every change to a RAM byte, the 6502's writes and any
// other writer's, Cpu6502CacheRemapped() whenever Cpu6502Page's answers change, and
// Cpu6502CacheReset before the first run. Each instruction in a block checks the budget as the
// plain loop does, so a run ends where the plain loop's would. Interrupts are taken between
// blocks, later than the plain loop takes them when the IRQ line rises inside one. A branch to an
// instruction of its own block stays in it, and a block that ends with the next one decoded and
// no interrupt due goes straight into it.
#ifndef CPU6502_CACHE_BLOCKS
#define CPU6502_CACHE_BLOCKS 4096  // a power of two
#endif
#ifndef CPU6502_CACHE_UOPS
#define CPU6502_CACHE_UOPS 16384
#endif
#define CPU6502_BLOCK_UOPS    40
#define CPU6502_BLOCK_NONE    0xffff  // Cpu6502Block.Start: nothing at Pc a block holds
#define CPU6502_REWRITES_MAX  8       // rewrites of a page's code, in 64 flushes, before it is left uncached

typedef struct {
   uint8_t Kind;   // Cpu6502UopKind
   uint8_t Cy;     // its cycles, without a page cross or a branch taken
   uint8_t Val;    // an immediate; a branch's cycles when taken, | CPU6502_UOP_IN
   uint8_t In;     // instructions from the block's start through this one
   uint16_t Ea;    // the operand: an address, a zero-page base, a branch's target, what JSR pushes
   uint16_t Pc;    // its own; Cpu6502U_End's is where the block goes on
} Cpu6502Uop;
#define CPU6502_UOP_IN 0x80   // a branch's target is in its block: Ea is the uop's distance to it

typedef struct {
   uint16_t Pc, Gen;
   uint16_t Start;  // into Uops, or CPU6502_BLOCK_NONE
   uint8_t PageNo[2];
   const uint8_t *Page[2];  // what Cpu6502Page gave for each when it was decoded
} Cpu6502Block;

typedef struct {
   bool Dirtied;   // a write changed decoded code or the banking: the block stops after it
   uint16_t Gen, Used;
   uint32_t Decodes, Flushes, Rewrites;
   uint64_t Ran;   // instructions run from blocks
   uint8_t RewritesBy[256];
   uint8_t Code[0x10000 / 8];  // a bit per RAM byte some block was decoded from
   Cpu6502Block Blocks[CPU6502_CACHE_BLOCKS];
   Cpu6502Uop Uops[CPU6502_CACHE_UOPS];
} Cpu6502Cache;

CPU6502_INLINE Cpu6502Cache *Cpu6502CacheOf(void);
CPU6502_INLINE const uint8_t *Cpu6502Page(unsigned Page);
CPU6502_INLINE bool Cpu6502PageIsRam(unsigned Page);

static CPU6502_EXEC_FN __attribute__((unused, noinline)) void Cpu6502CacheFlush(Cpu6502Cache *C)
{
   if (++C->Gen == 0)
   {
      for (unsigned i = 0; i < CPU6502_CACHE_BLOCKS; i++) C->Blocks[i].Gen = 0;
      C->Gen = 1;
   }
   C->Used = 0;
   memset(C->Code, 0, sizeof C->Code);
   // a page's rewrites count for a while: code loaded over code now and then is cached again
   if ((++C->Flushes & 63) == 0) memset(C->RewritesBy, 0, sizeof C->RewritesBy);
}

static CPU6502_EXEC_FN __attribute__((unused, noinline)) void Cpu6502CacheReset(Cpu6502Cache *C)
{
   memset(C, 0, offsetof(Cpu6502Cache, Blocks));
   for (unsigned i = 0; i < CPU6502_CACHE_BLOCKS; i++) C->Blocks[i].Gen = 0;
   C->Gen = 1;
}

static CPU6502_EXEC_FN __attribute__((unused, noinline)) void Cpu6502CacheRewrite(uint16_t Addr)
{
   Cpu6502Cache *C = Cpu6502CacheOf();
   C->Rewrites++;
   if (C->RewritesBy[Addr >> 8] < 255) C->RewritesBy[Addr >> 8]++;
   Cpu6502CacheFlush(C);
   C->Dirtied = true;
}

CPU6502_INLINE void Cpu6502CacheRemapped(void) { Cpu6502CacheOf()->Dirtied = true; }

CPU6502_INLINE void Cpu6502CacheWrote(uint16_t Addr)
{
   if (Addr >= 0x200 && (Cpu6502CacheOf()->Code[Addr >> 3] >> (Addr & 7) & 1)) Cpu6502CacheRewrite(Addr);
}

// Each kind's handler is in Cpu6502Run. A read group's seven are its immediate, zp, abs, zp,X,
// abs,X, abs,Y and (zp),Y forms, in that order. One list gives the enum and Run's dispatch table,
// which must be in the same order.
#define CPU6502_U7(X, n) X(n##I) X(n##Z) X(n##A) X(n##Zx) X(n##Ax) X(n##Ay) X(n##Iy)
#define CPU6502_U4(X, n) X(n##Z) X(n##A) X(n##Zx) X(n##Ax)
#define CPU6502_UOPS(X) \
   X(End) X(Rts) X(JmpInd) X(Jsr) X(Jmp) X(Bpl) X(Bmi) X(Bvc) X(Bvs) X(Bcc) X(Bcs) X(Bne) X(Beq)           \
   CPU6502_U7(X, Ora) CPU6502_U7(X, And) CPU6502_U7(X, Eor) CPU6502_U7(X, Adc) CPU6502_U7(X, Lda)        \
   CPU6502_U7(X, Cmp) CPU6502_U7(X, Sbc)                                                               \
   X(LdxI) X(LdxZ) X(LdxA) X(LdxZy) X(LdxAy) X(LdyI) X(LdyZ) X(LdyA) X(LdyZx) X(LdyAx)                 \
   X(CpxI) X(CpxZ) X(CpxA) X(CpyI) X(CpyZ) X(CpyA) X(BitZ) X(BitA)                                     \
   X(StaZ) X(StaA) X(StaZx) X(StaAx) X(StaAy) X(StaIy) X(StxZ) X(StxA) X(StxZy) X(StyZ) X(StyA) X(StyZx) \
   CPU6502_U4(X, Asl) CPU6502_U4(X, Rol) CPU6502_U4(X, Lsr) CPU6502_U4(X, Ror) CPU6502_U4(X, Dec)      \
   CPU6502_U4(X, Inc)                                                                                  \
   X(AslAcc) X(RolAcc) X(LsrAcc) X(RorAcc) X(Tax) X(Tay) X(Txa) X(Tya) X(Tsx) X(Txs)                   \
   X(Inx) X(Iny) X(Dex) X(Dey) X(Clc) X(Sec) X(Clv) X(Cld) X(Sed) X(Nop) X(Pha) X(Php) X(Pla)
#define CPU6502_UENUM(k) Cpu6502U_##k,
typedef enum {
   CPU6502_UOPS(CPU6502_UENUM)
   Cpu6502U_None,
} Cpu6502UopKind;
#undef CPU6502_UENUM

typedef enum { Cpu6502M_Imp, Cpu6502M_Imm, Cpu6502M_Zp, Cpu6502M_Abs, Cpu6502M_Rel, Cpu6502M_Jmp, Cpu6502M_Jsr, Cpu6502M_End } Cpu6502UopMode;

typedef struct {
   uint8_t Kind, Mode, Len, Cy;
} Cpu6502UopInfo;

static CPU6502_EXEC_FN __attribute__((unused)) Cpu6502UopInfo Cpu6502UopFor(uint8_t Op)
{
   Cpu6502UopInfo I = { Cpu6502U_None, Cpu6502M_Imp, 1, 2 };
   if ((Op & 3) == 1)  // ORA AND EOR ADC STA LDA CMP SBC
   {
      // Nibble tables, which as arrays would be data in RAM1 on the Teensy. The form by (Op >> 2)
      // & 7, 15 for (zp,X), then the cycles by form.
      const unsigned F = 0x4536201fu >> 4 * ((Op >> 2) & 7) & 15, Op5 = Op >> 5;
      const unsigned G = Op5 < 4 ? Op5 : Op5 == 4 ? 15 : Op5 - 1;  // the read group, 15 for STA
      if (F == 15) return I;
      I.Mode = F == 0 ? Cpu6502M_Imm : (F == 2 || F == 4 || F == 5) ? Cpu6502M_Abs : Cpu6502M_Zp;
      I.Len = I.Mode == Cpu6502M_Abs ? 3 : 2;
      if (G == 15)
      {
         if (F == 0) return I;
         I.Kind = (uint8_t)(Cpu6502U_StaZ + F - 1);
         I.Cy = (uint8_t)(0x6554430u >> 4 * F & 15);
         return I;
      }
      I.Kind = (uint8_t)(Cpu6502U_OraI + 7 * G + F);
      I.Cy = (uint8_t)(0x5444432u >> 4 * F & 15);
      return I;
   }
   const unsigned Op5 = Op >> 5;
   if ((Op & 7) == 6 && Op5 != 4 && Op5 != 5)  // ASL ROL LSR ROR DEC INC on memory
   {
      const unsigned F = (Op >> 3) & 3;  // Z A Zx Ax
      I.Kind = (uint8_t)(Cpu6502U_AslZ + 4 * (Op5 < 4 ? Op5 : Op5 - 2) + F);
      I.Mode = (F & 1) ? Cpu6502M_Abs : Cpu6502M_Zp;
      I.Len = (F & 1) ? 3 : 2;
      I.Cy = (uint8_t)(0x7665u >> 4 * F & 15);
      return I;
   }
#define CPU6502_UOP(k, m, l, c) I.Kind = Cpu6502U_##k; I.Mode = Cpu6502M_##m; I.Len = l; I.Cy = c; break;
   switch (Op)
   {
      case 0x0a: CPU6502_UOP(AslAcc, Imp, 1, 2)
      case 0x2a: CPU6502_UOP(RolAcc, Imp, 1, 2)
      case 0x4a: CPU6502_UOP(LsrAcc, Imp, 1, 2)
      case 0x6a: CPU6502_UOP(RorAcc, Imp, 1, 2)
      case 0x86: CPU6502_UOP(StxZ, Zp, 2, 3)
      case 0x8e: CPU6502_UOP(StxA, Abs, 3, 4)
      case 0x96: CPU6502_UOP(StxZy, Zp, 2, 4)
      case 0x84: CPU6502_UOP(StyZ, Zp, 2, 3)
      case 0x8c: CPU6502_UOP(StyA, Abs, 3, 4)
      case 0x94: CPU6502_UOP(StyZx, Zp, 2, 4)
      case 0xa2: CPU6502_UOP(LdxI, Imm, 2, 2)
      case 0xa6: CPU6502_UOP(LdxZ, Zp, 2, 3)
      case 0xae: CPU6502_UOP(LdxA, Abs, 3, 4)
      case 0xb6: CPU6502_UOP(LdxZy, Zp, 2, 4)
      case 0xbe: CPU6502_UOP(LdxAy, Abs, 3, 4)
      case 0xa0: CPU6502_UOP(LdyI, Imm, 2, 2)
      case 0xa4: CPU6502_UOP(LdyZ, Zp, 2, 3)
      case 0xac: CPU6502_UOP(LdyA, Abs, 3, 4)
      case 0xb4: CPU6502_UOP(LdyZx, Zp, 2, 4)
      case 0xbc: CPU6502_UOP(LdyAx, Abs, 3, 4)
      case 0xe0: CPU6502_UOP(CpxI, Imm, 2, 2)
      case 0xe4: CPU6502_UOP(CpxZ, Zp, 2, 3)
      case 0xec: CPU6502_UOP(CpxA, Abs, 3, 4)
      case 0xc0: CPU6502_UOP(CpyI, Imm, 2, 2)
      case 0xc4: CPU6502_UOP(CpyZ, Zp, 2, 3)
      case 0xcc: CPU6502_UOP(CpyA, Abs, 3, 4)
      case 0x24: CPU6502_UOP(BitZ, Zp, 2, 3)
      case 0x2c: CPU6502_UOP(BitA, Abs, 3, 4)
      case 0x10: CPU6502_UOP(Bpl, Rel, 2, 2)
      case 0x30: CPU6502_UOP(Bmi, Rel, 2, 2)
      case 0x50: CPU6502_UOP(Bvc, Rel, 2, 2)
      case 0x70: CPU6502_UOP(Bvs, Rel, 2, 2)
      case 0x90: CPU6502_UOP(Bcc, Rel, 2, 2)
      case 0xb0: CPU6502_UOP(Bcs, Rel, 2, 2)
      case 0xd0: CPU6502_UOP(Bne, Rel, 2, 2)
      case 0xf0: CPU6502_UOP(Beq, Rel, 2, 2)
      case 0x4c: CPU6502_UOP(Jmp, Jmp, 3, 3)
      case 0x20: CPU6502_UOP(Jsr, Jsr, 3, 6)
      case 0x60: CPU6502_UOP(Rts, End, 1, 6)
      case 0x6c: CPU6502_UOP(JmpInd, End, 3, 5)
      case 0xaa: CPU6502_UOP(Tax, Imp, 1, 2)
      case 0xa8: CPU6502_UOP(Tay, Imp, 1, 2)
      case 0x8a: CPU6502_UOP(Txa, Imp, 1, 2)
      case 0x98: CPU6502_UOP(Tya, Imp, 1, 2)
      case 0xba: CPU6502_UOP(Tsx, Imp, 1, 2)
      case 0x9a: CPU6502_UOP(Txs, Imp, 1, 2)
      case 0xe8: CPU6502_UOP(Inx, Imp, 1, 2)
      case 0xc8: CPU6502_UOP(Iny, Imp, 1, 2)
      case 0xca: CPU6502_UOP(Dex, Imp, 1, 2)
      case 0x88: CPU6502_UOP(Dey, Imp, 1, 2)
      case 0x18: CPU6502_UOP(Clc, Imp, 1, 2)
      case 0x38: CPU6502_UOP(Sec, Imp, 1, 2)
      case 0xb8: CPU6502_UOP(Clv, Imp, 1, 2)
      case 0xd8: CPU6502_UOP(Cld, Imp, 1, 2)
      case 0xf8: CPU6502_UOP(Sed, Imp, 1, 2)
      case 0xea: CPU6502_UOP(Nop, Imp, 1, 2)
      case 0x48: CPU6502_UOP(Pha, Imp, 1, 3)
      case 0x08: CPU6502_UOP(Php, Imp, 1, 3)
      case 0x68: CPU6502_UOP(Pla, Imp, 1, 4)
      default: break;
   }
#undef CPU6502_UOP
   return I;
}

CPU6502_INLINE bool Cpu6502CacheablePage(const Cpu6502Cache *C, unsigned Page)
{
   return Page >= 2 && Cpu6502Page(Page) && C->RewritesBy[Page] < CPU6502_REWRITES_MAX;
}

CPU6502_INLINE void Cpu6502BranchIn(Cpu6502Uop *Br, const Cpu6502Uop *To)
{
   Br->Val |= CPU6502_UOP_IN;
   Br->Ea = (uint16_t)(int16_t)(To - Br);
}

CPU6502_INLINE unsigned Cpu6502BlockSlot(uint16_t Pc) { return (Pc ^ Pc >> 11) & (CPU6502_CACHE_BLOCKS - 1); }

// The block at Pc into B, its slot
static CPU6502_EXEC_FN __attribute__((unused, noinline)) Cpu6502Block *Cpu6502CacheDecode(Cpu6502Cache *C, uint16_t Pc, Cpu6502Block *B)
{
   const unsigned P0 = Pc >> 8;
   if (C->Used > CPU6502_CACHE_UOPS - CPU6502_BLOCK_UOPS) Cpu6502CacheFlush(C);
   C->Decodes++;
   B->Pc = Pc;
   B->Gen = C->Gen;
   B->Start = CPU6502_BLOCK_NONE;
   B->PageNo[0] = B->PageNo[1] = (uint8_t)P0;
   B->Page[0] = B->Page[1] = Cpu6502Page(P0);
   if (!Cpu6502CacheablePage(C, P0)) return B;
   Cpu6502Uop *const First = &C->Uops[C->Used];
   Cpu6502Uop *U = First;
   uint16_t At = Pc;
   unsigned Jumps = 0;
   // A branch to an instruction in the block goes on in it rather than leave: loops, and the
   // short forward branch around an instruction or two. Ahead holds the branches whose target
   // may come later.
   Cpu6502Uop *Ahead[4];
   unsigned Aheads = 0;
   while (U - First < CPU6502_BLOCK_UOPS - 1)
   {
      const unsigned Pg = At >> 8;
      const uint8_t *Page;
      if (Pg == B->PageNo[0]) Page = B->Page[0];
      else if (Pg == B->PageNo[1]) Page = B->Page[1];
      else if (B->PageNo[1] == B->PageNo[0] && Cpu6502CacheablePage(C, Pg))
      {
         B->PageNo[1] = (uint8_t)Pg;
         Page = B->Page[1] = Cpu6502Page(Pg);
      }
      else break;
      const uint8_t *Code = &Page[At & 0xff];
      const Cpu6502UopInfo I = Cpu6502UopFor(Code[0]);
      if (I.Kind == Cpu6502U_None || (At & 0xff) + I.Len > 0x100) break;
      if (Cpu6502PageIsRam(Pg))
         for (unsigned k = 0; k < I.Len; k++) C->Code[(At + k) >> 3] |= (uint8_t)(1 << ((At + k) & 7));
      const uint16_t Next = (uint16_t)(At + I.Len);
      const uint16_t Operand = (uint16_t)(I.Len == 3 ? Code[1] | Code[2] << 8 : I.Len == 2 ? Code[1] : 0);
      U->Kind = I.Kind;
      const bool WritesZp = I.Kind == Cpu6502U_StaZ || I.Kind == Cpu6502U_StxZ || I.Kind == Cpu6502U_StyZ ||
                            (I.Kind >= Cpu6502U_AslZ && I.Kind <= Cpu6502U_IncAx && (I.Kind - Cpu6502U_AslZ) % 4 == 0);
      if (WritesZp && Operand < 2)
         U->Kind = (uint8_t)(I.Kind + 1);  // its absolute form, which checks Dirtied: a write to the port remaps
      U->Cy = I.Cy;
      U->Val = 0;
      U->In = (uint8_t)(U - First + 1);
      U->Ea = Operand;
      U->Pc = At;
      if (I.Mode == Cpu6502M_Imm) U->Val = Code[1];
      else if (I.Mode == Cpu6502M_Rel)
      {
         U->Ea = (uint16_t)(Next + (int8_t)Code[1]);
         U->Val = ((Next ^ U->Ea) & 0xff00) ? 2 : 1;
      }
      else if (I.Mode == Cpu6502M_Jsr) U->Ea = (uint16_t)(At + 2);
      for (unsigned k = 0; k < Aheads;)
         if (Ahead[k]->Ea == At) Cpu6502BranchIn(Ahead[k], U), Ahead[k] = Ahead[--Aheads];
         else k++;
      if (I.Mode == Cpu6502M_Rel)
      {
         Cpu6502Uop *To = First;
         while (To <= U && To->Pc != U->Ea) To++;
         if (To <= U) Cpu6502BranchIn(U, To);
         else if (Aheads < 4) Ahead[Aheads++] = U;
      }
      U++;
      if (I.Mode == Cpu6502M_End) goto Done;
      At = Next;
      if (I.Mode == Cpu6502M_Jsr || I.Mode == Cpu6502M_Jmp)
      {
         At = Operand;
         if (Operand == Pc || ++Jumps > 4) break;
      }
   }
   if (U == First) return B;
   U->Kind = Cpu6502U_End;
   U->Cy = 0;
   U->Val = 0;
   U->In = (uint8_t)(U - First + 1);
   U->Ea = 0;
   U->Pc = At;
   U++;
Done:
   B->Start = C->Used;
   C->Used = (uint16_t)(C->Used + (U - First));
   return B;
}
#endif

// One instruction, with PC past its opcode, reading its operands through Cpu6502Read: Exec's,
// and Run's for code whose bytes Cpu6502Code does not give. A copy of the instruction switch apart
// from Run's, whose own copy, reading plain memory, is half the size for it.
static CPU6502_EXEC_FN __attribute__((unused, noinline)) Cpu6502Stop Cpu6502OpRead(Cpu6502 *R, uint8_t Op, uint32_t *Cy, uint32_t *In, uint32_t *Nz)
{
   return Cpu6502Op(R, Op, NULL, Cy, In, Nz);
}

// Run holds its own copy of the instruction switch, not inlined into its callers, so the loop
// that runs nearly everything is one function the cache can hold.
// Runs until Cycles reaches Until or a JAM, ANE or LXA, taking an NMI or IRQ between
// instructions. On a stop other than the budget, PC is on the opcode that stopped it.
static CPU6502_FN __attribute__((unused, noinline, optimize("no-crossjumping"))) Cpu6502Stop Cpu6502Run(Cpu6502 *Cpu, uint64_t Until)
{
   Cpu6502 R = *Cpu;
   uint32_t Nz = Cpu6502NzFromP(R.P);
   Cpu6502Stop Stop = Cpu6502_Budget;
#ifdef CPU6502_RUN_CACHE
   Cpu6502Cache *const C = Cpu6502CacheOf();
#endif
   while (Stop == Cpu6502_Budget && R.Cycles < Until)
   {
      // The loop counts in 32 bits: R's 64-bit counters, and Until, took six of the M7's
      // registers and pushed A, P and S out to the stack on every instruction.
      const uint64_t Left = Until - R.Cycles;
      const uint32_t Budget = Left > 0x40000000u ? 0x40000000u : (uint32_t)Left;
      uint32_t Cy = 0, In = 0;
#ifdef CPU6502_RUN_CACHE
      bool NmiDue = false;  // taken by a block's way into the next, for the loop here to answer
      uint32_t Plain = 0;   // of In, those run outside blocks: C->Ran counts the rest
#endif
      while (Cy < Budget)
      {
#ifdef CPU6502_RUN_CACHE
         if (NmiDue || Cpu6502TakeNmi())
#else
         if (Cpu6502TakeNmi())
#endif
         {
#ifdef CPU6502_RUN_CACHE
            NmiDue = false;
#endif
            R.P = Cpu6502PWithNz(R.P, Nz);
            Cpu6502Interrupt(&R, CPU6502_VECTOR_NMI, 0);
            Cy += 7;
         }
         else if (!(R.P & CPU6502_I) && Cpu6502IrqLine())
         {
            R.P = Cpu6502PWithNz(R.P, Nz);
            Cpu6502Interrupt(&R, CPU6502_VECTOR_IRQ, 0);
            Cy += 7;
         }
#ifdef CPU6502_RUN_CACHE
         {
            Cpu6502Block *B = &C->Blocks[Cpu6502BlockSlot(R.PC)];
            if (B->Pc != R.PC || B->Gen != C->Gen || Cpu6502Page(B->PageNo[0]) != B->Page[0] ||
                Cpu6502Page(B->PageNo[1]) != B->Page[1])
               B = Cpu6502CacheDecode(C, R.PC, B);
            if (B->Start != CPU6502_BLOCK_NONE && Cy < Budget)
            {
               const Cpu6502Uop *U = &C->Uops[B->Start];
               C->Dirtied = false;
               uint16_t Ea;
               uint8_t V, T;
               uint32_t Done;
               // Cycles left before the budget, in place of Cy, whose compare with Budget kept
               // Budget in a register the handlers need, or on the stack read at every uop
               int32_t CyLeft = (int32_t)(Budget - Cy);
#define UNZ(v)    Cpu6502SetNz(&Nz, (uint8_t)(v))
#define UZ        ((uint8_t)U->Ea)
#define UZX       ((uint8_t)(U->Ea + R.X))
#define UZY       ((uint8_t)(U->Ea + R.Y))
#define UCROSS(b) do { if (((b) ^ Ea) & 0xff00) CyLeft--; } while (0)
#define UAX(rd)   do { Ea = (uint16_t)(U->Ea + R.X); if (rd) UCROSS(U->Ea); } while (0)
#define UAY(rd)   do { Ea = (uint16_t)(U->Ea + R.Y); if (rd) UCROSS(U->Ea); } while (0)
#define UIY(rd)   do { const uint16_t B_ = (uint16_t)(CPU6502_READ_LOW(UZ) | CPU6502_READ_LOW((uint8_t)(UZ + 1)) << 8); \
                       Ea = (uint16_t)(B_ + R.Y); if (rd) UCROSS(B_); } while (0)
   // Each handler ends in its own jump to the next, whose target the M7 predicts from that
   // handler's last: one shared jump, as a switch compiles to, is mispredicted on most uops.
   // Labels as values are GNU C, which every compiler that builds this (GCC, Clang) takes.
#define UK(k)     U_##k
#define UGO       goto *UTab[U->Kind]
#define UNEXT     do { U++; if (CyLeft <= 0) goto CacheBefore; CyLeft -= U->Cy; UGO; } while (0)
#define CPU6502_ULABEL(k) &&U_##k,
               static void *const UTab[] = { CPU6502_UOPS(CPU6502_ULABEL) };
#undef CPU6502_ULABEL
               CyLeft -= U->Cy;  // the block's first uop: Cy < Budget lets it run
               UGO;
   // one read and one copy of the operation per group: seven of each cost ITCM a bank
#define UGROUP(n, OPER) \
   UK(n##I): V = U->Val; goto UOp_##n;     \
   UK(n##Z): V = CPU6502_READ_LOW(UZ); goto UOp_##n;   \
   UK(n##A): Ea = U->Ea; goto URead_##n;   \
   UK(n##Zx): V = CPU6502_READ_LOW(UZX); goto UOp_##n; \
   UK(n##Ax): UAX(1); goto URead_##n;      \
   UK(n##Ay): UAY(1); goto URead_##n;      \
   UK(n##Iy): UIY(1);                      \
   URead_##n: V = Cpu6502Read(Ea);         \
   UOp_##n: OPER; UNEXT;
   // a store that may have changed decoded code, or the banking ($00/$01), ends the block after it
#define USTORE(ea, v) do { Cpu6502Write(ea, v); if (C->Dirtied) goto CacheDirtied; } while (0)
   // a zero-page store the decode left in its zero-page form: never to the port at $00/$01
#define UZP_STORE(ea, v) do { if ((ea) < 2) __builtin_unreachable(); Cpu6502Write(ea, v); } while (0)
#define URMW(n, OPER) \
   UK(n##Z): Ea = UZ; goto URmw_##n;                                                     \
   UK(n##Zx): Ea = UZX; goto URmw_##n;                                                    \
   UK(n##A): Ea = U->Ea; goto URmw_##n;                                                   \
   UK(n##Ax): UAX(0);                                                                       \
   URmw_##n: T = V = Cpu6502Read(Ea); OPER; Cpu6502Modify(Ea, T, V); if (C->Dirtied) goto CacheDirtied; UNEXT;
   // a branch taken to an instruction in this block goes on in it (CPU6502_UOP_IN, set by the decode)
#define UBRANCH(n, cond) \
   UK(n): if (cond) { CyLeft -= U->Val & 3; if (U->Val & CPU6502_UOP_IN) goto UJump; R.PC = U->Ea; goto CacheOut; } UNEXT;
#define UO_ADC do { if (R.P & CPU6502_D) { Cpu6502Adc(&R, V); Nz = Cpu6502NzFromP(R.P); } else Cpu6502AdcBinary(&R, V, &Nz); } while (0)
#define UO_SBC do { if (R.P & CPU6502_D) { Cpu6502Sbc(&R, V); Nz = Cpu6502NzFromP(R.P); } else Cpu6502AdcBinary(&R, (uint8_t)~V, &Nz); } while (0)
#define UO_CMP(reg) do { R.P = (uint8_t)((R.P & ~CPU6502_C) | ((reg) >= V)); (void)UNZ((reg) - V); } while (0)
#define UO_ASL do { R.P = (uint8_t)((R.P & ~CPU6502_C) | V >> 7); V = UNZ(V << 1); } while (0)
#define UO_LSR do { R.P = (uint8_t)((R.P & ~CPU6502_C) | (V & 1)); V = UNZ(V >> 1); } while (0)
#define UO_ROL do { const unsigned C_ = R.P & CPU6502_C; R.P = (uint8_t)((R.P & ~CPU6502_C) | V >> 7); V = UNZ(V << 1 | C_); } while (0)
#define UO_ROR do { const unsigned C_ = R.P & CPU6502_C; R.P = (uint8_t)((R.P & ~CPU6502_C) | (V & 1)); V = UNZ(V >> 1 | C_ << 7); } while (0)
               UGROUP(Ora, R.A = UNZ(R.A | V))
               UGROUP(And, R.A = UNZ(R.A & V))
               UGROUP(Eor, R.A = UNZ(R.A ^ V))
               UGROUP(Adc, UO_ADC)
               UGROUP(Lda, R.A = UNZ(V))
               UGROUP(Cmp, UO_CMP(R.A))
               UGROUP(Sbc, UO_SBC)

               UK(LdxI): R.X = UNZ(U->Val); UNEXT;
               UK(LdxZ): R.X = UNZ(CPU6502_READ_LOW(UZ)); UNEXT;
               UK(LdxA): R.X = UNZ(Cpu6502Read(U->Ea)); UNEXT;
               UK(LdxZy): R.X = UNZ(CPU6502_READ_LOW(UZY)); UNEXT;
               UK(LdxAy): UAY(1); R.X = UNZ(Cpu6502Read(Ea)); UNEXT;
               UK(LdyI): R.Y = UNZ(U->Val); UNEXT;
               UK(LdyZ): R.Y = UNZ(CPU6502_READ_LOW(UZ)); UNEXT;
               UK(LdyA): R.Y = UNZ(Cpu6502Read(U->Ea)); UNEXT;
               UK(LdyZx): R.Y = UNZ(CPU6502_READ_LOW(UZX)); UNEXT;
               UK(LdyAx): UAX(1); R.Y = UNZ(Cpu6502Read(Ea)); UNEXT;
               UK(CpxI): V = U->Val; UO_CMP(R.X); UNEXT;
               UK(CpxZ): V = CPU6502_READ_LOW(UZ); UO_CMP(R.X); UNEXT;
               UK(CpxA): V = Cpu6502Read(U->Ea); UO_CMP(R.X); UNEXT;
               UK(CpyI): V = U->Val; UO_CMP(R.Y); UNEXT;
               UK(CpyZ): V = CPU6502_READ_LOW(UZ); UO_CMP(R.Y); UNEXT;
               UK(CpyA): V = Cpu6502Read(U->Ea); UO_CMP(R.Y); UNEXT;
               UK(BitZ): V = CPU6502_READ_LOW(UZ); goto UBit;
               UK(BitA): V = Cpu6502Read(U->Ea);
               UBit: R.P = (uint8_t)((R.P & ~CPU6502_V) | (V & CPU6502_V)); Nz = (R.A & V) | (V & 0x80u) << 1; UNEXT;

               UK(StaZ): Ea = UZ; UZP_STORE(Ea, R.A); UNEXT;
               UK(StaZx): USTORE(UZX, R.A); UNEXT;
               UK(StaA): USTORE(U->Ea, R.A); UNEXT;
               UK(StaAx): UAX(0); USTORE(Ea, R.A); UNEXT;
               UK(StaAy): UAY(0); USTORE(Ea, R.A); UNEXT;
               UK(StaIy): UIY(0); USTORE(Ea, R.A); UNEXT;
               UK(StxZ): Ea = UZ; UZP_STORE(Ea, R.X); UNEXT;
               UK(StxZy): USTORE(UZY, R.X); UNEXT;
               UK(StxA): USTORE(U->Ea, R.X); UNEXT;
               UK(StyZ): Ea = UZ; UZP_STORE(Ea, R.Y); UNEXT;
               UK(StyZx): USTORE(UZX, R.Y); UNEXT;
               UK(StyA): USTORE(U->Ea, R.Y); UNEXT;

               URMW(Asl, UO_ASL)
               URMW(Rol, UO_ROL)
               URMW(Lsr, UO_LSR)
               URMW(Ror, UO_ROR)
               URMW(Dec, V = UNZ(V - 1))
               URMW(Inc, V = UNZ(V + 1))
               UK(AslAcc): V = R.A; UO_ASL; R.A = V; UNEXT;
               UK(RolAcc): V = R.A; UO_ROL; R.A = V; UNEXT;
               UK(LsrAcc): V = R.A; UO_LSR; R.A = V; UNEXT;
               UK(RorAcc): V = R.A; UO_ROR; R.A = V; UNEXT;

               UK(Tax): R.X = UNZ(R.A); UNEXT;
               UK(Tay): R.Y = UNZ(R.A); UNEXT;
               UK(Txa): R.A = UNZ(R.X); UNEXT;
               UK(Tya): R.A = UNZ(R.Y); UNEXT;
               UK(Tsx): R.X = UNZ(R.S); UNEXT;
               UK(Txs): R.S = R.X; UNEXT;
               UK(Inx): R.X = UNZ(R.X + 1); UNEXT;
               UK(Iny): R.Y = UNZ(R.Y + 1); UNEXT;
               UK(Dex): R.X = UNZ(R.X - 1); UNEXT;
               UK(Dey): R.Y = UNZ(R.Y - 1); UNEXT;
               UK(Clc): R.P &= (uint8_t)~CPU6502_C; UNEXT;
               UK(Sec): R.P |= CPU6502_C; UNEXT;
               UK(Clv): R.P &= (uint8_t)~CPU6502_V; UNEXT;
               UK(Cld): R.P &= (uint8_t)~CPU6502_D; UNEXT;
               UK(Sed): R.P |= CPU6502_D; UNEXT;
               UK(Nop): UNEXT;
               UK(Pha): Cpu6502Push(&R, R.A); UNEXT;
               UK(Php): Cpu6502Push(&R, Cpu6502PWithNz(R.P, Nz) | CPU6502_B | CPU6502_U); UNEXT;
               UK(Pla): R.A = UNZ(Cpu6502Pull(&R)); UNEXT;

               UBRANCH(Bpl, !(Nz & 0x180))
               UBRANCH(Bmi, Nz & 0x180)
               UBRANCH(Bvc, !(R.P & CPU6502_V))
               UBRANCH(Bvs, R.P & CPU6502_V)
               UBRANCH(Bcc, !(R.P & CPU6502_C))
               UBRANCH(Bcs, R.P & CPU6502_C)
               UBRANCH(Bne, (uint8_t)Nz)
               UBRANCH(Beq, !(uint8_t)Nz)

               UK(Jmp): UNEXT;
               UK(Jsr): Cpu6502Push(&R, (uint8_t)(U->Ea >> 8)); Cpu6502Push(&R, (uint8_t)U->Ea); UNEXT;
               UK(Rts): Cpu6502PullPc(&R); goto CacheOut;
               UK(JmpInd):  // the NMOS part does not carry into the pointer's high byte
                  Ea = U->Ea;
                  R.PC = (uint16_t)(Cpu6502Read(Ea) | Cpu6502Read((uint16_t)((Ea & 0xff00) | (uint8_t)(Ea + 1))) << 8);
                  goto CacheOut;
               UK(End):
                  goto CacheBefore;
               // On to the uop U->Ea away, counting the instructions so far as though the block
               // had ended here and started again there, so every exit's count still holds. An
               // interrupt that rises meanwhile waits for the block to leave, as in any block; the
               // budget still ends a loop here.
            UJump:
               {
                  const Cpu6502Uop *To = U + (int16_t)U->Ea;
                  In += (uint32_t)U->In - (uint32_t)(To->In - 1);
                  U = To;
                  if (CyLeft <= 0) goto CacheBefore;
                  CyLeft -= U->Cy;
                  UGO;
               }
            CacheBefore:  // U has not run: the count is of those before it
               R.PC = U->Pc;
               Done = (uint32_t)U->In - 1;
               goto CacheCount;
            CacheDirtied:
               R.PC = U[1].Pc;
            CacheOut:
               Done = U->In;
            CacheCount:
               In += Done;
               // Straight into the next block where it is decoded and no interrupt is due,
               // without the loop around: the block's own way out keeps the state in registers
               if (CyLeft > 0)
               {
                  if (Cpu6502TakeNmi())
                  {
                     NmiDue = true;
                     goto CacheLeave;
                  }
                  if (!(R.P & CPU6502_I) && Cpu6502IrqLine()) goto CacheLeave;
                  const Cpu6502Block *Next = &C->Blocks[Cpu6502BlockSlot(R.PC)];
                  if (Next->Pc == R.PC && Next->Gen == C->Gen && Next->Start != CPU6502_BLOCK_NONE &&
                      Cpu6502Page(Next->PageNo[0]) == Next->Page[0] && Cpu6502Page(Next->PageNo[1]) == Next->Page[1])
                  {
                     U = &C->Uops[Next->Start];
                     C->Dirtied = false;
                     CyLeft -= U->Cy;
                     UGO;
                  }
               }
            CacheLeave:
               Cy = (uint32_t)((int32_t)Budget - CyLeft);
               continue;
#undef UNZ
#undef UZ
#undef UZX
#undef UZY
#undef UCROSS
#undef UAX
#undef UAY
#undef UIY
#undef UK
#undef UGO
#undef UNEXT
#undef UGROUP
#undef USTORE
#undef URMW
#undef UBRANCH
#undef UO_ADC
#undef UO_SBC
#undef UO_CMP
#undef UO_ASL
#undef UO_LSR
#undef UO_ROL
#undef UO_ROR
            }
         }
#endif
#ifdef CPU6502_RUN_CACHE
         Plain++;
#endif
         const uint8_t *Code = Cpu6502Code(R.PC);
         if (Code)
         {
            R.PC++;
            Stop = Cpu6502Op(&R, *Code, Code, &Cy, &In, &Nz);
         }
         else  // code on I/O, or in a page's last two bytes: rare, and out of line
         {
            const uint8_t Op = Cpu6502Read(R.PC);
            Cpu6502 Q = R;   // copies, so no address of Run's escapes, as for Cpu6502Undoc
            Q.PC++;
            uint32_t QCy = 0, QIn = 0, QNz = Nz;
            Stop = Cpu6502OpRead(&Q, Op, &QCy, &QIn, &QNz);
            R = Q;
            Nz = QNz;
            Cy += QCy;
            In += QIn;
         }
         if (Stop != Cpu6502_Budget)
         {
            R.PC--;
#ifdef CPU6502_RUN_CACHE
            Plain--;  // a JAM, ANE or LXA does not count
#endif
            break;
         }
      }
      R.Cycles += Cy;
      R.Instructions += In;
#ifdef CPU6502_RUN_CACHE
      C->Ran += In - Plain;
#endif
   }
   R.P = Cpu6502PWithNz(R.P, Nz);
   *Cpu = R;
   return Stop;
}

// Runs one instruction whose opcode is Op rather than the byte at PC, which a caller uses to run
// the instruction it patched over with a JAM. PC is on the patched byte, and moves past it.
static CPU6502_EXEC_FN __attribute__((unused, noinline)) Cpu6502Stop Cpu6502Exec(Cpu6502 *Cpu, uint8_t Op)
{
   Cpu6502 R = *Cpu;
   R.PC++;
   uint32_t Cy = 0, In = 0, Nz = Cpu6502NzFromP(R.P);
   Cpu6502Stop Stop = Cpu6502OpRead(&R, Op, &Cy, &In, &Nz);
   if (Stop != Cpu6502_Budget) R.PC--;
   R.P = Cpu6502PWithNz(R.P, Nz);
   R.Cycles += Cy;
   R.Instructions += In;
   *Cpu = R;
   return Stop;
}

#endif
