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
#include <stdint.h>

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
   Cpu6502_Aborted,    // PC is on an instruction the includer's bus refused (CPU6502_ABORTABLE)
} Cpu6502Stop;

CPU6502_INLINE uint8_t Cpu6502Read(uint16_t Addr);
CPU6502_INLINE void Cpu6502Write(uint16_t Addr, uint8_t Value);
CPU6502_INLINE void Cpu6502Modify(uint16_t Addr, uint8_t Old, uint8_t New);
CPU6502_INLINE bool Cpu6502IrqLine(void);
CPU6502_INLINE bool Cpu6502TakeNmi(void);

// An includer that defines CPU6502_ABORTABLE also defines Cpu6502Aborted: true once its bus has
// refused an access of the instruction running. Run then puts the registers back as they were
// before that instruction and stops on its opcode, for something else to run it.
#ifdef CPU6502_ABORTABLE
CPU6502_INLINE bool Cpu6502Aborted(void);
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
   return Cpu6502Read(0x100 | R->S);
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

CPU6502_INLINE uint8_t Cpu6502NZ(Cpu6502 *R, uint8_t V)
{
   R->P = (R->P & ~(CPU6502_N | CPU6502_Z)) | (V & CPU6502_N) | (V ? 0 : CPU6502_Z);
   return V;
}

CPU6502_INLINE void Cpu6502Adc(Cpu6502 *R, uint8_t V);
CPU6502_INLINE void Cpu6502Sbc(Cpu6502 *R, uint8_t V);

static CPU6502_UNDOC_FN __attribute__((unused, noinline)) Cpu6502Stop Cpu6502Undoc(Cpu6502 *R, uint8_t Op, uint32_t *Cy, uint32_t *In);

// One instruction, with PC already past the opcode. Inlined into its two callers so that R, a
// local copy, stays in registers: the bus writes through uint8_t, which may alias anything.
// Its cycles and its count go to *Cy and *In, 32-bit counters the caller adds to R's.
CPU6502_INLINE Cpu6502Stop Cpu6502Op(Cpu6502 *R, uint8_t Op, uint32_t *Cy, uint32_t *In)
{
   uint16_t Ea = 0;
   uint8_t V, T;
   unsigned Sum;

#define FETCH()    Cpu6502Read(R->PC++)
#define CY(n)      (*Cy += (n))
#define SETF(f, on) (R->P = (on) ? (R->P | (f)) : (R->P & ~(f)))
#define NZ(v)      Cpu6502NZ(R, (uint8_t)(v))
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
#define O_ADC  Cpu6502Adc(R, V)
#define O_SBC  Cpu6502Sbc(R, V)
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
      Bit: V = Cpu6502Read(Ea); SETF(CPU6502_Z, (R->A & V) == 0); R->P = (R->P & 0x3f) | (V & 0xc0); break;

      BRANCH(0x10, !(R->P & CPU6502_N))
      BRANCH(0x30, R->P & CPU6502_N)
      BRANCH(0x50, !(R->P & CPU6502_V))
      BRANCH(0x70, R->P & CPU6502_V)
      BRANCH(0x90, !(R->P & CPU6502_C))
      BRANCH(0xb0, R->P & CPU6502_C)
      BRANCH(0xd0, !(R->P & CPU6502_Z))
      BRANCH(0xf0, R->P & CPU6502_Z)

      case 0x4c: CY(3); A_ABS(); R->PC = Ea; break;
      case 0x6c: CY(5); A_ABS();  // the NMOS part does not carry into the pointer's high byte
         R->PC = Cpu6502Read(Ea) | Cpu6502Read((Ea & 0xff00) | (uint8_t)(Ea + 1)) << 8; break;
      case 0x20: CY(6); A_ABS(); R->PC--; Cpu6502Push(R, R->PC >> 8); Cpu6502Push(R, (uint8_t)R->PC); R->PC = Ea; break;
      case 0x60: CY(6); Cpu6502PullPc(R); break;
      case 0x40: CY(6); R->P = Cpu6502Pull(R) | CPU6502_U; R->P &= ~CPU6502_B;
         Ea = Cpu6502Pull(R); R->PC = Ea | Cpu6502Pull(R) << 8; break;
      case 0x00: CY(7); R->PC++; Cpu6502Interrupt(R, CPU6502_VECTOR_IRQ, CPU6502_B); break;

      case 0x48: CY(3); Cpu6502Push(R, R->A); break;
      case 0x08: CY(3); Cpu6502Push(R, R->P | CPU6502_B | CPU6502_U); break;
      case 0x68: CY(4); R->A = NZ(Cpu6502Pull(R)); break;
      case 0x28: CY(4); R->P = (Cpu6502Pull(R) & ~CPU6502_B) | CPU6502_U; break;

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
         uint32_t UCy = 0, UIn = 0;
         Cpu6502Stop Stop = Cpu6502Undoc(&U, Op, &UCy, &UIn);
         *R = U;
         *Cy += UCy;
         *In += UIn;
         return Stop;
      }
   }
   (*In)++;
   return Cpu6502_Budget;
}

// The undocumented opcodes but the JAMs, ANE and LXA: Cpu6502Op's switch, continued
static CPU6502_UNDOC_FN __attribute__((unused, noinline)) Cpu6502Stop Cpu6502Undoc(Cpu6502 *R, uint8_t Op, uint32_t *Cy, uint32_t *In)
{
   uint16_t Ea = 0;
   uint8_t V, T;
   unsigned Sum;

   switch (Op)
   {
      COMBO(0x07, (O_ASL, R->A = NZ(R->A | V)))              // SLO
      COMBO(0x27, (O_ROL, R->A = NZ(R->A & V)))              // RLA
      COMBO(0x47, (O_LSR, R->A = NZ(R->A ^ V)))              // SRE
      COMBO(0x67, (O_ROR, Cpu6502Adc(R, V)))                 // RRA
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
   SETF(CPU6502_N, R->P & CPU6502_C);
   SETF(CPU6502_Z, T == 0);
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

// Run and Exec each hold their own copy of the instruction switch, not inlined into their
// callers, so the loop that runs nearly everything is one function the cache can hold.
// Runs until Cycles reaches Until or a JAM, ANE or LXA, taking an NMI or IRQ between
// instructions. On a stop other than the budget, PC is on the opcode that stopped it.
static CPU6502_FN __attribute__((unused, noinline)) Cpu6502Stop Cpu6502Run(Cpu6502 *Cpu, uint64_t Until)
{
   Cpu6502 R = *Cpu;
   Cpu6502Stop Stop = Cpu6502_Budget;
   while (Stop == Cpu6502_Budget && R.Cycles < Until)
   {
      // The loop counts in 32 bits: R's 64-bit counters, and Until, took six of the M7's
      // registers and pushed A, P and S out to the stack on every instruction.
      const uint64_t Left = Until - R.Cycles;
      const uint32_t Budget = Left > 0x40000000u ? 0x40000000u : (uint32_t)Left;
      uint32_t Cy = 0, In = 0;
      while (Cy < Budget)
      {
         if (Cpu6502TakeNmi()) { Cpu6502Interrupt(&R, CPU6502_VECTOR_NMI, 0); Cy += 7; }
         else if (!(R.P & CPU6502_I) && Cpu6502IrqLine()) { Cpu6502Interrupt(&R, CPU6502_VECTOR_IRQ, 0); Cy += 7; }
#ifdef CPU6502_ABORTABLE
         // Packed into two words, not a copy of R, which would put R on the stack. An
         // instruction adds fewer than 256 cycles and at most one to the count, so their low
         // bytes say how far to wind back.
         const uint32_t PcPS = R.PC | (uint32_t)R.P << 16 | (uint32_t)R.S << 24;
         const uint32_t AXYC = R.A | (uint32_t)R.X << 8 | (uint32_t)R.Y << 16 | (Cy & 0xff) << 24;
         const uint8_t InLo = (uint8_t)In;
#endif
         uint8_t Op = Cpu6502Read(R.PC++);
         Stop = Cpu6502Op(&R, Op, &Cy, &In);
#ifdef CPU6502_ABORTABLE
         if (Cpu6502Aborted())
         {
            R.PC = (uint16_t)PcPS;
            R.P = (uint8_t)(PcPS >> 16);
            R.S = (uint8_t)(PcPS >> 24);
            R.A = (uint8_t)AXYC;
            R.X = (uint8_t)(AXYC >> 8);
            R.Y = (uint8_t)(AXYC >> 16);
            Cy -= (uint8_t)((uint8_t)Cy - (uint8_t)(AXYC >> 24));
            In -= (uint8_t)((uint8_t)In - InLo);
            Stop = Cpu6502_Aborted;
            break;
         }
#endif
         if (Stop != Cpu6502_Budget)
         {
            R.PC--;
            break;
         }
      }
      R.Cycles += Cy;
      R.Instructions += In;
   }
   *Cpu = R;
   return Stop;
}

// Runs one instruction whose opcode is Op rather than the byte at PC, which a caller uses to run
// the instruction it patched over with a JAM. PC is on the patched byte, and moves past it.
static CPU6502_EXEC_FN __attribute__((unused, noinline)) Cpu6502Stop Cpu6502Exec(Cpu6502 *Cpu, uint8_t Op)
{
   Cpu6502 R = *Cpu;
   R.PC++;
   uint32_t Cy = 0, In = 0;
   Cpu6502Stop Stop = Cpu6502Op(&R, Op, &Cy, &In);
   if (Stop != Cpu6502_Budget) R.PC--;
   R.Cycles += Cy;
   R.Instructions += In;
   *Cpu = R;
   return Stop;
}

#endif
