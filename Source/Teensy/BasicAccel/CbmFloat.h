// SPDX-License-Identifier: MIT
//
// BASIC V2's float arithmetic in C, with the same results as the C64 ROM to the bit, including
// the zero-page side effects and the registers and flags each routine returns:
//
//   CbmFAddT  FADDT $B86A  FAC = ARG + FAC   `+`, and FADD ($B867) after CONUPK
//   CbmFSubT  FSUBT $B853  FAC = ARG - FAC   `-`, and FSUB ($B850) after CONUPK
//   CbmFMultT FMULTT $BA2B FAC = ARG * FAC   `*`, and FMULT ($BA28) after CONUPK
//   CbmFDivT  FDIVT $BB12  FAC = ARG / FAC   `/`, and FDIV ($BB0F) after CONUPK
//   CbmFin    FIN   $BCF3  FAC = the number in the text at TXTPTR ($7A/$7B)
//   CbmFinMemoized  CbmFin, answered from a memo of earlier calls on the same text
//   CbmFAdd, CbmFSub, CbmFMult, CbmFDiv: FADD $B867, FSUB $B850, FMULT $BA28, FDIV $BB0F,
//             the same with ARG first unpacked (CONUPK) from the float at A/Y
//   CbmQint   QINT  $BC9B  $62-$65 = FAC's integer part, signed 32-bit
//   CbmAyint  AYINT $B1BF  QINT for -32768 to 32767
//   CbmPoly1  POLY1 $E043  FAC = x * P(x^2), x = FAC, P's table at A/Y
//   CbmPoly2  POLY2 $E059  FAC = P(x), x = FAC, P's table at A/Y
//   CbmLog    LOG   $B9EA  FAC = LOG(FAC)
//   CbmSin    SIN   $E26B  FAC = SIN(FAC)
//   CbmCos    COS   $E264  FAC = COS(FAC)
// The last five read the ROMs' constants from their own copy: the hook addresses assume the
// stock BASIC 901226-01 and KERNAL 901227-03.
//
// Each entry is where the ROM's routes into the routine meet. Every caller of the arithmetic
// leaves N/Z set from $61 (FIN's digit loop, $BD8E, does it with LDX $61, so A is not always
// $61); the C reads $61 instead. Every caller of FIN arrives from CHRGET or CHRGOT, or ($AEAD)
// with a CMP that leaves the carry as CHRGET would, so A and C follow from the byte at TXTPTR.
// A cartridge sees only memory, not the registers or flags, so each call reports in CbmCpu.Set
// the registers and flags it determined. The rest keep whatever the caller had, exactly as the
// ROM leaves them.
//
// The code follows the ROM instruction by instruction, with the flags, except where the outcome
// is the same done at once: FMULTT's shift-and-add loop, as five multiplies; all but the last
// step of NORMLZ's two loops and of MULSHF's bit loop, whose last step sets the registers and
// flags; and CONUPK from memory outside the zero page. Stack-page bytes the ROM writes below
// the stack pointer (return addresses, FDIVT's PHP) are not modeled.
//
// The firmware does not hook the ROM with it yet. IOH_Debug's float hand-off test runs it for
// Source/C64/FloatHandoff, to measure the cost on hardware; Source/Teensy/tests/cbm-float.test.js
// checks it against the ROM, and tools/basic-accel/ models the speedup in VICE.
//
// Decimal mode is not modeled. With D set the ROM's ADCs are BCD and its results are garbage;
// BASIC never runs with D set.
#ifndef CBM_FLOAT_H
#define CBM_FLOAT_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// Where the code and its tables go. Nothing here runs on the PHI2 path, so the firmware
// defines these as FLASHMEM and PROGMEM before including this file.
#ifndef CBM_FLOAT_FN
#define CBM_FLOAT_FN
#endif
#ifndef CBM_FLOAT_DATA
#define CBM_FLOAT_DATA
#endif

#define CBM_FLAG_C 0x01
#define CBM_FLAG_Z 0x02
#define CBM_FLAG_V 0x40
#define CBM_FLAG_N 0x80

#define CBM_SET_A  0x0100
#define CBM_SET_X  0x0200
#define CBM_SET_Y  0x0400

// The zero page the arithmetic reads: $61-$70. It writes $26-$2A (FDIVT's last quotient store,
// STA $29,X with X = 1, lands in $2A), $56 (FADDT's copy of FAC's rounding byte) and $61-$70.
// FIN reads $68 and CHRGET ($73-$8A, TXTPTR included) and the text; it writes $22-$23 (DIV10's
// MOVFM pointer), $26-$2A, $56, $5D-$70 and TXTPTR.
// After a result other than Done Cpu->Zp holds scratch, none of it the ROM's: nothing is
// written back.
#define CBM_FLOAT_READ_FIRST  0x61
#define CBM_FLOAT_READ_LAST   0x70

typedef struct {
   uint8_t Zp[256];
   uint8_t A, X, Y, P;
   uint16_t Set;  // CBM_SET_* and CBM_FLAG_* this call determined
   // POLY reads its table through it, and POLY2 the byte at $57A2: false where a read is not
   // plain memory, and the ROM must run
   bool (*Peek)(uint16_t Addr, uint8_t *Value);
} CbmCpu;

// FIN's view of the text: Bytes[0] is at TXTPTR on entry. Used is how many it read.
typedef struct {
   const uint8_t *Bytes;
   unsigned Len;
   unsigned Used;
} CbmText;

typedef enum {
   CbmFloat_Done,      // Cpu holds the ROM's result; the ROM routine would RTS to its caller
   CbmFloat_Native,    // let the ROM run: it raises ?OVERFLOW or ?DIVISION BY ZERO itself, or
                       // (FIN) CHRGET is not the ROM's own
   CbmFloat_MoreText,  // FIN read past Text.Len: run it again with more of the text
} CbmFloatResult;

// ---- one 6502 instruction each, on the registers, flags and zero page ----

static inline CBM_FLOAT_FN void CbmFlag(CbmCpu *Cpu, uint8_t Flag, bool On)
{
   Cpu->P = On ? Cpu->P | Flag : Cpu->P & ~Flag;
   Cpu->Set |= Flag;
}

// The flags in Mask to Bits, in one write: every byte of Zp a routine writes may alias P and Set,
// so each separate write is a load and a store of both
static inline CBM_FLOAT_FN void CbmFlags(CbmCpu *Cpu, uint8_t Mask, uint8_t Bits)
{
   Cpu->P = (uint8_t)((Cpu->P & ~Mask) | Bits);
   Cpu->Set |= Mask;
}

static inline CBM_FLOAT_FN uint8_t CbmNZBits(uint8_t Value) { return (uint8_t)((Value & CBM_FLAG_N) | (Value ? 0 : CBM_FLAG_Z)); }

static inline CBM_FLOAT_FN uint8_t CbmNZ(CbmCpu *Cpu, uint8_t Value)
{
   CbmFlags(Cpu, CBM_FLAG_N | CBM_FLAG_Z, CbmNZBits(Value));
   return Value;
}

// N, Z and C at once: the shifts and compares
static inline CBM_FLOAT_FN uint8_t CbmNZC(CbmCpu *Cpu, uint8_t Value, bool Carry)
{
   CbmFlags(Cpu, CBM_FLAG_N | CBM_FLAG_Z | CBM_FLAG_C, (uint8_t)(CbmNZBits(Value) | (Carry ? CBM_FLAG_C : 0)));
   return Value;
}

static inline CBM_FLOAT_FN bool CbmC(const CbmCpu *Cpu) { return Cpu->P & CBM_FLAG_C; }
static inline CBM_FLOAT_FN bool CbmN(const CbmCpu *Cpu) { return Cpu->P & CBM_FLAG_N; }
static inline CBM_FLOAT_FN bool CbmZ(const CbmCpu *Cpu) { return Cpu->P & CBM_FLAG_Z; }

static inline CBM_FLOAT_FN void CbmLda(CbmCpu *Cpu, uint8_t Value) { Cpu->A = CbmNZ(Cpu, Value); Cpu->Set |= CBM_SET_A; }
static inline CBM_FLOAT_FN void CbmLdx(CbmCpu *Cpu, uint8_t Value) { Cpu->X = CbmNZ(Cpu, Value); Cpu->Set |= CBM_SET_X; }
static inline CBM_FLOAT_FN void CbmLdy(CbmCpu *Cpu, uint8_t Value) { Cpu->Y = CbmNZ(Cpu, Value); Cpu->Set |= CBM_SET_Y; }

static inline CBM_FLOAT_FN uint8_t CbmAdc(CbmCpu *Cpu, uint8_t A, uint8_t B)
{
   unsigned Sum = A + B + CbmC(Cpu);
   uint8_t R = (uint8_t)Sum;
   CbmFlags(Cpu, CBM_FLAG_N | CBM_FLAG_Z | CBM_FLAG_C | CBM_FLAG_V,
            (uint8_t)(CbmNZBits(R) | (Sum > 0xff ? CBM_FLAG_C : 0) | (~(A ^ B) & (A ^ R) & 0x80 ? CBM_FLAG_V : 0)));
   return R;
}

static inline CBM_FLOAT_FN void CbmAdcA(CbmCpu *Cpu, uint8_t Value) { Cpu->A = CbmAdc(Cpu, Cpu->A, Value); Cpu->Set |= CBM_SET_A; }
static inline CBM_FLOAT_FN void CbmSbcA(CbmCpu *Cpu, uint8_t Value) { CbmAdcA(Cpu, (uint8_t)~Value); }
static inline CBM_FLOAT_FN void CbmEorA(CbmCpu *Cpu, uint8_t Value) { CbmLda(Cpu, Cpu->A ^ Value); }

static inline CBM_FLOAT_FN void CbmCmp(CbmCpu *Cpu, uint8_t Reg, uint8_t Value)
{
   CbmNZC(Cpu, (uint8_t)(Reg - Value), Reg >= Value);
}

static inline CBM_FLOAT_FN uint8_t CbmAsl(CbmCpu *Cpu, uint8_t Value)
{
   return CbmNZC(Cpu, (uint8_t)(Value << 1), Value & 0x80);
}

static inline CBM_FLOAT_FN uint8_t CbmLsr(CbmCpu *Cpu, uint8_t Value)
{
   return CbmNZC(Cpu, Value >> 1, Value & 1);
}

static inline CBM_FLOAT_FN uint8_t CbmRol(CbmCpu *Cpu, uint8_t Value)
{
   return CbmNZC(Cpu, (uint8_t)(Value << 1 | CbmC(Cpu)), Value & 0x80);
}

static inline CBM_FLOAT_FN uint8_t CbmRor(CbmCpu *Cpu, uint8_t Value)
{
   return CbmNZC(Cpu, (uint8_t)(Value >> 1 | CbmC(Cpu) << 7), Value & 1);
}

static inline CBM_FLOAT_FN uint8_t CbmInc(CbmCpu *Cpu, uint8_t Value) { return CbmNZ(Cpu, Value + 1); }
static inline CBM_FLOAT_FN uint8_t CbmDec(CbmCpu *Cpu, uint8_t Value) { return CbmNZ(Cpu, Value - 1); }

static inline CBM_FLOAT_FN void CbmBit(CbmCpu *Cpu, uint8_t Value)
{
   CbmFlags(Cpu, CBM_FLAG_N | CBM_FLAG_V | CBM_FLAG_Z, (uint8_t)((Value & 0xc0) | ((Cpu->A & Value) ? 0 : CBM_FLAG_Z)));
}

// ---- the ROM's shared pieces ----

// $B8F7 (from $B8F9: $B8FB is STA $66 alone): FAC = 0
static inline CBM_FLOAT_FN CbmFloatResult CbmZeroFac(CbmCpu *Cpu)
{
   CbmLda(Cpu, 0);
   Cpu->Zp[0x61] = 0;
   Cpu->Zp[0x66] = 0;
   return CbmFloat_Done;
}

// $B936: a carry out of the mantissa shifts it right into a bumped exponent
static inline CBM_FLOAT_FN CbmFloatResult CbmCarryIntoFac(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   if (!CbmC(Cpu)) return CbmFloat_Done;
   Zp[0x61] = CbmInc(Cpu, Zp[0x61]);
   if (Zp[0x61] == 0) return CbmFloat_Native;  // $B97E ?OVERFLOW ERROR
   Zp[0x62] = CbmRor(Cpu, Zp[0x62]);
   Zp[0x63] = CbmRor(Cpu, Zp[0x63]);
   Zp[0x64] = CbmRor(Cpu, Zp[0x64]);
   Zp[0x65] = CbmRor(Cpu, Zp[0x65]);
   Zp[0x70] = CbmRor(Cpu, Zp[0x70]);
   return CbmFloat_Done;
}

// FAC's mantissa and rounding byte, $62-$65:$70, as one number
static inline CBM_FLOAT_FN uint64_t CbmGet40(const uint8_t *Zp)
{
   return (uint64_t)Zp[0x62] << 32 | (uint64_t)Zp[0x63] << 24 | (uint64_t)Zp[0x64] << 16 | (uint64_t)Zp[0x65] << 8 | Zp[0x70];
}

static inline CBM_FLOAT_FN void CbmPut40(uint8_t *Zp, uint64_t M)
{
   Zp[0x62] = (uint8_t)(M >> 32);
   Zp[0x63] = (uint8_t)(M >> 24);
   Zp[0x64] = (uint8_t)(M >> 16);
   Zp[0x65] = (uint8_t)(M >> 8);
   Zp[0x70] = (uint8_t)M;
}

// The registers and flags as locals, so that the compiler keeps them in registers: in CbmCpu
// every byte stored to Zp may alias them, and each instruction loads and stores them again.
// N and Z are those of Nz.
typedef struct {
   uint8_t A, X, Y, Nz;
   bool C, V;
} CbmRegs;

static inline CBM_FLOAT_FN uint8_t CbmRNz(CbmRegs *R, uint8_t Value) { R->Nz = Value; return Value; }

static inline CBM_FLOAT_FN uint8_t CbmRAdc(CbmRegs *R, uint8_t A, uint8_t B)
{
   unsigned Sum = A + B + R->C;
   uint8_t Out = (uint8_t)Sum;
   R->C = Sum > 0xff;
   R->V = ~(A ^ B) & (A ^ Out) & 0x80;
   return CbmRNz(R, Out);
}

static inline CBM_FLOAT_FN uint8_t CbmRRor(CbmRegs *R, uint8_t Value)
{
   uint8_t Out = (uint8_t)(Value >> 1 | R->C << 7);
   R->C = Value & 1;
   return CbmRNz(R, Out);
}

static inline CBM_FLOAT_FN uint8_t CbmRRol(CbmRegs *R, uint8_t Value)
{
   uint8_t Out = (uint8_t)(Value << 1 | R->C);
   R->C = Value >> 7;
   return CbmRNz(R, Out);
}

// R back into Cpu, every register and flag but I and D, as the routines that use R all set them
static inline CBM_FLOAT_FN void CbmRPut(CbmCpu *Cpu, const CbmRegs *R)
{
   Cpu->A = R->A;
   Cpu->X = R->X;
   Cpu->Y = R->Y;
   Cpu->P = (uint8_t)((Cpu->P & ~(CBM_FLAG_N | CBM_FLAG_V | CBM_FLAG_Z | CBM_FLAG_C)) | (R->Nz & CBM_FLAG_N) |
                      (R->V ? CBM_FLAG_V : 0) | (R->Nz ? 0 : CBM_FLAG_Z) | (R->C ? CBM_FLAG_C : 0));
   Cpu->Set |= CBM_SET_A | CBM_SET_X | CBM_SET_Y | CBM_FLAG_N | CBM_FLAG_V | CBM_FLAG_Z | CBM_FLAG_C;
}

// $B8D7 NORMLZ: whole bytes, then bits; FAC = 0 if it underflows
static CBM_FLOAT_FN CbmFloatResult CbmNormalize(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   CbmRegs R = { 0, 0, 0, 0, false, false };  // LDY #0, TYA, CLC; every path sets X and V
   CbmFloatResult Result = CbmFloat_Done;
   // All but the last of the steps of each loop at once: none of them carries anything into the
   // next but the mantissa and A, and the last one, run below, sets the registers and flags.
   unsigned Bytes = 0;
   while (Bytes < 4 && Zp[0x62 + Bytes] == 0) Bytes++;
   if (Bytes > 1) {
      uint64_t M = CbmGet40(Zp);
      CbmPut40(Zp, M << 8 * (Bytes - 1));
      R.A = (uint8_t)(8 * (Bytes - 1));
   }
   for (;;) {
      R.X = CbmRNz(&R, Zp[0x62]);
      if (R.Nz) break;
      Zp[0x62] = Zp[0x63];
      Zp[0x63] = Zp[0x64];
      Zp[0x64] = Zp[0x65];
      Zp[0x65] = R.X = Zp[0x70];
      Zp[0x70] = R.Y;
      R.A = CbmRAdc(&R, R.A, 8);
      R.C = R.A >= 0x20;  // CMP #$20
      if (!CbmRNz(&R, (uint8_t)(R.A - 0x20))) goto Zero;
   }
   {
      unsigned Bits = 0;
      while (!(Zp[0x62] << Bits & 0x80)) Bits++;
      if (Bits > 1) {
         CbmPut40(Zp, CbmGet40(Zp) << (Bits - 1));
         R.A = (uint8_t)(R.A + Bits - 1);
         R.Nz = 1;
      }
   }
   while (!(R.Nz & 0x80)) {
      R.A = CbmRAdc(&R, R.A, 1);
      R.C = Zp[0x70] >> 7;
      Zp[0x70] = (uint8_t)(Zp[0x70] << 1);
      Zp[0x65] = CbmRRol(&R, Zp[0x65]);
      Zp[0x64] = CbmRRol(&R, Zp[0x64]);
      Zp[0x63] = CbmRRol(&R, Zp[0x63]);
      Zp[0x62] = CbmRRol(&R, Zp[0x62]);
   }
   R.C = true;
   R.A = CbmRAdc(&R, R.A, (uint8_t)~Zp[0x61]);
   if (R.C) goto Zero;
   R.A = CbmRNz(&R, R.A ^ 0xff);
   Zp[0x61] = R.A = CbmRAdc(&R, R.A, 1);
   if (R.C) {  // $B936
      if ((Zp[0x61] = CbmRNz(&R, (uint8_t)(Zp[0x61] + 1))) == 0) Result = CbmFloat_Native;  // ?OVERFLOW ERROR
      else {
         Zp[0x62] = CbmRRor(&R, Zp[0x62]);
         Zp[0x63] = CbmRRor(&R, Zp[0x63]);
         Zp[0x64] = CbmRRor(&R, Zp[0x64]);
         Zp[0x65] = CbmRRor(&R, Zp[0x65]);
         Zp[0x70] = CbmRRor(&R, Zp[0x70]);
      }
   }
   CbmRPut(Cpu, &R);
   return Result;
Zero:  // $B8F7
   R.A = CbmRNz(&R, 0);
   Zp[0x61] = 0;
   Zp[0x66] = 0;
   CbmRPut(Cpu, &R);
   return CbmFloat_Done;
}

// $B947: negate FAC, sign and mantissa; from $B94D, the mantissa only. The ROM complements each
// byte through A, $70 last, then INCs from $70 up until a byte is not 0, which leaves N and Z.
static CBM_FLOAT_FN void CbmNegate(CbmCpu *Cpu, bool Sign)
{
   uint8_t *Zp = Cpu->Zp;
   if (Sign) Zp[0x66] = (uint8_t)~Zp[0x66];
   const uint64_t M = CbmGet40(Zp);
   const uint64_t Negated = (0 - M) & 0xffffffffffull;
   CbmPut40(Zp, Negated);
   unsigned Shift = 0;
   while (Shift < 32 && !(uint8_t)(Negated >> Shift)) Shift += 8;
   CbmNZ(Cpu, (uint8_t)(Negated >> Shift));
   Cpu->A = (uint8_t)~M;
   Cpu->Set |= CBM_SET_A;
}

static CBM_FLOAT_FN void CbmNegateFac(CbmCpu *Cpu) { CbmNegate(Cpu, true); }

// $B9A6, the bit loop of MULSHF: shift the mantissa at X (and A, its rounding byte) right once
// per INY until Y reaches 0. Entered at $B9B0 after the caller's own LSR of the top byte.
static CBM_FLOAT_FN void CbmShiftBits(CbmCpu *Cpu, uint8_t X, bool AtB9B0)
{
   uint8_t *Zp = Cpu->Zp;
   do {
      // All but the last step at once, as in CbmNormalize. Each step outside $B9B0 is an
      // arithmetic shift right: ASL, INC on a carry and ROR put the top byte back as it was.
      unsigned Left = (uint8_t)(0 - Cpu->Y);
      if (!AtB9B0 && (Left == 0 || Left > 1)) {
         unsigned N = (Left ? Left : 256) - 1;
         int64_t M = (int64_t)((uint64_t)Zp[X + 1] << 56 | (uint64_t)Zp[X + 2] << 48 | (uint64_t)Zp[X + 3] << 40 |
                               (uint64_t)Zp[X + 4] << 32 | (uint64_t)Cpu->A << 24);
         M >>= N < 40 ? N : 40;
         Zp[X + 1] = (uint8_t)(M >> 56);
         Zp[X + 2] = (uint8_t)(M >> 48);
         Zp[X + 3] = (uint8_t)(M >> 40);
         Zp[X + 4] = (uint8_t)(M >> 32);
         Cpu->A = (uint8_t)(M >> 24);
         Cpu->Y = (uint8_t)(Cpu->Y + N);
      }
      if (!AtB9B0) {
         Zp[X + 1] = CbmAsl(Cpu, Zp[X + 1]);
         if (CbmC(Cpu)) Zp[X + 1] = CbmInc(Cpu, Zp[X + 1]);
         Zp[X + 1] = CbmRor(Cpu, Zp[X + 1]);
         Zp[X + 1] = CbmRor(Cpu, Zp[X + 1]);
      }
      AtB9B0 = false;
      Zp[X + 2] = CbmRor(Cpu, Zp[X + 2]);
      Zp[X + 3] = CbmRor(Cpu, Zp[X + 3]);
      Zp[X + 4] = CbmRor(Cpu, Zp[X + 4]);
      Cpu->A = CbmRor(Cpu, Cpu->A);
      CbmLdy(Cpu, Cpu->Y + 1);
   } while (!CbmZ(Cpu));
   CbmFlag(Cpu, CBM_FLAG_C, false);
}

// $B999: MULSHF from its ADC, with A a negative shift count: whole bytes (filling with $68),
// then bits
static CBM_FLOAT_FN void CbmShift(CbmCpu *Cpu, uint8_t X)
{
   uint8_t *Zp = Cpu->Zp;
   for (;;) {
      CbmAdcA(Cpu, 8);
      if (!CbmN(Cpu) && !CbmZ(Cpu)) break;
      CbmLdy(Cpu, Zp[X + 4]); Zp[0x70] = Cpu->Y;
      CbmLdy(Cpu, Zp[X + 3]); Zp[X + 4] = Cpu->Y;
      CbmLdy(Cpu, Zp[X + 2]); Zp[X + 3] = Cpu->Y;
      CbmLdy(Cpu, Zp[X + 1]); Zp[X + 2] = Cpu->Y;
      CbmLdy(Cpu, Zp[0x68]); Zp[X + 1] = Cpu->Y;
   }
   CbmSbcA(Cpu, 8);
   CbmLdy(Cpu, Cpu->A);
   CbmLda(Cpu, Zp[0x70]);
   if (CbmC(Cpu)) CbmFlag(Cpu, CBM_FLAG_C, false);
   else CbmShiftBits(Cpu, X, false);
}

// $BAB7 MULDIV: add the exponents for a multiply or divide. Done means FAC is now 0 (the ROM
// drops MULDIV's caller and returns from it).
typedef enum { CbmMulDiv_Go, CbmMulDiv_Zero, CbmMulDiv_Overflow } CbmMulDivResult;

static CBM_FLOAT_FN CbmMulDivResult CbmMulDiv(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   CbmLda(Cpu, Zp[0x69]);
   if (CbmZ(Cpu)) { CbmZeroFac(Cpu); return CbmMulDiv_Zero; }
   CbmFlag(Cpu, CBM_FLAG_C, false);
   CbmAdcA(Cpu, Zp[0x61]);
   if (!CbmC(Cpu)) {
      if (!CbmN(Cpu)) { CbmZeroFac(Cpu); return CbmMulDiv_Zero; }
   }
   else {
      if (CbmN(Cpu)) return CbmMulDiv_Overflow;
      CbmFlag(Cpu, CBM_FLAG_C, false);  // then BIT $1410, whose flags the ADC replaces
   }
   CbmAdcA(Cpu, 0x80);
   Zp[0x61] = Cpu->A;
   if (CbmZ(Cpu)) Zp[0x66] = Cpu->A;  // exponent 0 goes on via $B8FB with the sign cleared
   else {
      CbmLda(Cpu, Zp[0x6f]);
      Zp[0x66] = Cpu->A;
   }
   return CbmMulDiv_Go;
}

// $BB8F: product or quotient from $26-$29 into FAC, then normalize
static CBM_FLOAT_FN CbmFloatResult CbmResultToFac(CbmCpu *Cpu)
{
   for (int i = 0; i < 4; i++) {
      CbmLda(Cpu, Cpu->Zp[0x26 + i]);
      Cpu->Zp[0x62 + i] = Cpu->A;
   }
   return CbmNormalize(Cpu);
}

// ---- the routines ----

static CBM_FLOAT_FN CbmFloatResult CbmFAddFromB877(CbmCpu *Cpu);

static CBM_FLOAT_FN CbmFloatResult CbmFAddBody(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   if (Zp[0x61] == 0) {  // $BBFC MOVFA: FAC = ARG
      CbmLda(Cpu, Zp[0x6e]);
      Zp[0x66] = Cpu->A;
      for (uint8_t X = 5; X; X--) {
         CbmLda(Cpu, Zp[0x68 + X]);
         Zp[0x60 + X] = Cpu->A;
      }
      CbmLdx(Cpu, 0);
      Zp[0x70] = 0;
      return CbmFloat_Done;
   }
   CbmLdx(Cpu, Zp[0x70]);
   Zp[0x56] = Cpu->X;
   CbmLdx(Cpu, 0x69);
   CbmLda(Cpu, Zp[0x69]);
   return CbmFAddFromB877(Cpu);
}

// CbmShiftBits on R
static inline CBM_FLOAT_FN void CbmRShiftBits(CbmRegs *R, uint8_t *Zp, uint8_t X, bool AtB9B0)
{
   do {
      unsigned Left = (uint8_t)(0 - R->Y);
      if (!AtB9B0 && (Left == 0 || Left > 1)) {
         unsigned N = (Left ? Left : 256) - 1;
         int64_t M = (int64_t)((uint64_t)Zp[X + 1] << 56 | (uint64_t)Zp[X + 2] << 48 | (uint64_t)Zp[X + 3] << 40 |
                               (uint64_t)Zp[X + 4] << 32 | (uint64_t)R->A << 24);
         M >>= N < 40 ? N : 40;
         Zp[X + 1] = (uint8_t)(M >> 56);
         Zp[X + 2] = (uint8_t)(M >> 48);
         Zp[X + 3] = (uint8_t)(M >> 40);
         Zp[X + 4] = (uint8_t)(M >> 32);
         R->A = (uint8_t)(M >> 24);
         R->Y = (uint8_t)(R->Y + N);
      }
      if (!AtB9B0) {  // ASL, INC on a carry, ROR, ROR: an arithmetic shift right
         const uint8_t Top = Zp[X + 1];
         R->C = Top & 1;
         Zp[X + 1] = CbmRNz(R, (uint8_t)((Top & 0x80) | Top >> 1));
      }
      AtB9B0 = false;
      Zp[X + 2] = CbmRRor(R, Zp[X + 2]);
      Zp[X + 3] = CbmRRor(R, Zp[X + 3]);
      Zp[X + 4] = CbmRRor(R, Zp[X + 4]);
      R->A = CbmRRor(R, R->A);
      R->Y = CbmRNz(R, (uint8_t)(R->Y + 1));
   } while (R->Nz);
   R->C = false;
}

// CbmShift on R
static inline CBM_FLOAT_FN void CbmRShift(CbmRegs *R, uint8_t *Zp, uint8_t X)
{
   for (;;) {
      R->A = CbmRAdc(R, R->A, 8);
      if (R->Nz && !(R->Nz & 0x80)) break;
      Zp[0x70] = Zp[X + 4];
      Zp[X + 4] = Zp[X + 3];
      Zp[X + 3] = Zp[X + 2];
      Zp[X + 2] = Zp[X + 1];
      Zp[X + 1] = R->Y = CbmRNz(R, Zp[0x68]);
   }
   R->A = CbmRAdc(R, R->A, (uint8_t)~8);
   R->Y = R->A;
   R->A = CbmRNz(R, Zp[0x70]);
   if (R->C) R->C = false;
   else CbmRShiftBits(R, Zp, X, false);
}

// $B877, FADDT from its TAY, with A as ARG's exponent and X = $69. MUL10 enters here too, with
// A two more than FAC's own exponent: ARG + 4 * FAC.
static CBM_FLOAT_FN CbmFloatResult CbmFAddFromB877(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   if (Cpu->A == 0) {  // ARG = 0
      CbmLdy(Cpu, 0);
      return CbmFloat_Done;
   }
   CbmRegs R = { Cpu->A, Cpu->X, Cpu->A, 0, true, false };
   R.A = CbmRAdc(&R, R.A, (uint8_t)~Zp[0x61]);
   if (R.Nz) {
      if (R.C) {  // ARG's exponent is larger: shift FAC instead, and take ARG's exponent and sign
         Zp[0x61] = R.Y;
         Zp[0x66] = Zp[0x6e];
         R.A = CbmRAdc(&R, (uint8_t)~R.A, 0);
         R.Y = 0;
         Zp[0x56] = 0;
         R.X = CbmRNz(&R, 0x61);
      }
      else {
         R.Y = CbmRNz(&R, 0);
         Zp[0x70] = 0;
      }
      R.C = R.A >= 0xf9;  // CMP #$F9
      if ((uint8_t)(R.A - 0xf9) & 0x80) {
         CbmRNz(&R, (uint8_t)(R.A - 0xf9));
         CbmRShift(&R, Zp, R.X);
      }
      else {
         R.Y = R.A;
         R.A = Zp[0x70];
         R.C = Zp[R.X + 1] & 1;
         Zp[R.X + 1] = CbmRNz(&R, Zp[R.X + 1] >> 1);
         CbmRShiftBits(&R, Zp, R.X, true);
      }
   }

   CbmFloatResult Result = CbmFloat_Done;
   if (!(Zp[0x6f] & 0x80)) {  // $B8A3 BIT $6F, same signs: add ($B8FE)
      Zp[0x70] = R.A = CbmRAdc(&R, R.A, Zp[0x56]);
      for (int i = 3; i >= 0; i--) Zp[0x62 + i] = R.A = CbmRAdc(&R, Zp[0x62 + i], Zp[0x6a + i]);
      if (R.C) {  // $B936: a carry out shifts the mantissa right into a bumped exponent
         if ((Zp[0x61] = CbmRNz(&R, (uint8_t)(Zp[0x61] + 1))) == 0) Result = CbmFloat_Native;  // ?OVERFLOW ERROR
         else {
            Zp[0x62] = CbmRRor(&R, Zp[0x62]);
            Zp[0x63] = CbmRRor(&R, Zp[0x63]);
            Zp[0x64] = CbmRRor(&R, Zp[0x64]);
            Zp[0x65] = CbmRRor(&R, Zp[0x65]);
            Zp[0x70] = CbmRRor(&R, Zp[0x70]);
         }
      }
   }
   else {  // opposite signs: subtract the shifted one from the other
      R.Y = R.X == 0x69 ? 0x61 : 0x69;
      R.C = true;
      Zp[0x70] = R.A = CbmRAdc(&R, (uint8_t)~R.A, Zp[0x56]);
      for (int i = 4; i >= 1; i--) Zp[0x61 + i] = R.A = CbmRAdc(&R, Zp[R.Y + i], (uint8_t)~Zp[R.X + i]);
   }
   CbmRPut(Cpu, &R);
   if (!(Zp[0x6f] & 0x80) || Result != CbmFloat_Done) return Result;
   if (!R.C) CbmNegateFac(Cpu);
   return CbmNormalize(Cpu);
}

static CBM_FLOAT_FN CbmFloatResult CbmFAddT(CbmCpu *Cpu)
{
   Cpu->Set = 0;
   return CbmFAddBody(Cpu);
}

static CBM_FLOAT_FN CbmFloatResult CbmFSubBody(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   CbmLda(Cpu, Zp[0x66]);
   CbmEorA(Cpu, 0xff);
   Zp[0x66] = Cpu->A;
   CbmEorA(Cpu, Zp[0x6e]);
   Zp[0x6f] = Cpu->A;
   CbmLda(Cpu, Zp[0x61]);
   return CbmFAddBody(Cpu);
}

static CBM_FLOAT_FN CbmFloatResult CbmFSubT(CbmCpu *Cpu)
{
   Cpu->Set = 0;
   return CbmFSubBody(Cpu);
}

static inline CBM_FLOAT_FN uint32_t CbmGet32(const uint8_t *Zp, uint8_t At)
{
   return (uint32_t)Zp[At] << 24 | (uint32_t)Zp[At + 1] << 16 | (uint32_t)Zp[At + 2] << 8 | Zp[At + 3];
}

static CBM_FLOAT_FN CbmFloatResult CbmFMultBody(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   if (Zp[0x61] == 0) return CbmFloat_Done;  // FAC = 0: the ROM returns at once

   CbmMulDivResult Exponent = CbmMulDiv(Cpu);
   if (Exponent == CbmMulDiv_Overflow) return CbmFloat_Native;
   if (Exponent == CbmMulDiv_Zero) return CbmFloat_Done;

   // The multiplier bytes, lowest first. A nonzero byte is eight shift-and-add steps of ARG
   // into the 40-bit window $26-$29:$70, which is one 32x8 multiply-add. A zero byte $70-$63
   // goes to MULSHF ($B983) instead, which shifts in $68 a byte at a time; entered with carry
   // clear, it also makes one extra arithmetic shift right of $26-$29 and drops the bit it
   // shifted out (the ROM's own result, kept here on purpose). The registers and flags this
   // leaves are all replaced by $BB8F and NORMLZ.
   const uint32_t Arg = CbmGet32(Zp, 0x6a);
   const uint8_t Multiplier[5] = { Zp[0x70], Zp[0x65], Zp[0x64], Zp[0x63], Zp[0x62] };
   uint32_t Product = 0;
   uint8_t Low = 0;
   bool Carry = CbmC(Cpu);
   for (int i = 0; i < 5; i++) {
      uint8_t M = Multiplier[i];
      if (M == 0 && i < 4) {
         Low = (uint8_t)Product;
         Product = Product >> 8 | (uint32_t)Zp[0x68] << 24;
         if (!Carry) Product = (uint32_t)((int32_t)Product >> 1);
         Carry = false;
      }
      else {
         uint64_t Sum = Product + (uint64_t)M * Arg;
         Product = (uint32_t)(Sum >> 8);
         Low = (uint8_t)Sum;
         Carry = true;
      }
   }
   Zp[0x26] = Product >> 24;
   Zp[0x27] = Product >> 16;
   Zp[0x28] = Product >> 8;
   Zp[0x29] = Product;
   Zp[0x70] = Low;
   return CbmResultToFac(Cpu);
}

static CBM_FLOAT_FN CbmFloatResult CbmFMultT(CbmCpu *Cpu)
{
   Cpu->Set = 0;
   return CbmFMultBody(Cpu);
}

// $BC1B: round FAC's mantissa by its rounding byte
static CBM_FLOAT_FN CbmFloatResult CbmRoundFac(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   CbmLda(Cpu, Zp[0x61]);
   if (CbmZ(Cpu)) return CbmFloat_Done;
   Zp[0x70] = CbmAsl(Cpu, Zp[0x70]);
   if (!CbmC(Cpu)) return CbmFloat_Done;
   static const uint8_t CBM_FLOAT_DATA Carry[] = { 0x65, 0x64, 0x63, 0x62 };
   for (unsigned i = 0; i < sizeof Carry; i++)
      if ((Zp[Carry[i]] = CbmInc(Cpu, Zp[Carry[i]])) != 0) return CbmFloat_Done;
   return CbmCarryIntoFac(Cpu);  // $B938, carry still set from the ASL
}

static CBM_FLOAT_FN CbmFloatResult CbmFDivBody(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   if (Zp[0x61] == 0) return CbmFloat_Native;  // $BB8A ?DIVISION BY ZERO ERROR
   if (CbmRoundFac(Cpu) == CbmFloat_Native) return CbmFloat_Native;
   CbmLda(Cpu, 0);
   CbmFlag(Cpu, CBM_FLAG_C, true);
   CbmSbcA(Cpu, Zp[0x61]);
   Zp[0x61] = Cpu->A;
   CbmMulDivResult Exponent = CbmMulDiv(Cpu);
   if (Exponent == CbmMulDiv_Overflow) return CbmFloat_Native;
   if (Exponent == CbmMulDiv_Zero) return CbmFloat_Done;
   Zp[0x61] = CbmInc(Cpu, Zp[0x61]);
   if (CbmZ(Cpu)) return CbmFloat_Native;

   // Long division of ARG's mantissa by FAC's, a quotient bit per step, into $26-$29 and then
   // two bits of rounding byte. A holds the byte being built, with a 1 that falls out when it is
   // full; X counts the bytes from $FC, so the fifth lands in $2A. Where ARG's top bit is clear
   // after a shift the ROM skips the compare and takes the bit as 0, and a bit shifted out of ARG
   // takes it as 1. $BB8F and NORMLZ replace every register and flag this leaves, so only the
   // zero page is kept.
   uint32_t Arg = CbmGet32(Zp, 0x6a);
   const uint32_t Fac = CbmGet32(Zp, 0x62);
   uint8_t A = 1, X = 0xfc;
   bool Compare = true, Bit = false;
   for (;;) {
      if (Compare) Bit = Arg >= Fac;  // $BB29
      const bool Full = A & 0x80;     // $BB3F
      A = (uint8_t)(A << 1 | Bit);
      if (Full) {
         X++;
         Zp[(uint8_t)(0x29 + X)] = A;
         if (X == 0) A = 0x40;
         else if (!(X & 0x80)) break;  // $BB7E: the last two bits are the rounding byte
         else A = 1;
      }
      if (Bit) Arg -= Fac;            // $BB5D
      const bool Out = Arg >> 31;     // $BB4F: ARG <<= 1
      Arg <<= 1;
      Compare = !Out && (Arg >> 31);
      Bit = Out;
   }
   Zp[0x6a] = (uint8_t)(Arg >> 24);
   Zp[0x6b] = (uint8_t)(Arg >> 16);
   Zp[0x6c] = (uint8_t)(Arg >> 8);
   Zp[0x6d] = (uint8_t)Arg;
   Zp[0x70] = (uint8_t)(A << 6);
   Cpu->Set |= CBM_SET_A | CBM_SET_X | CBM_SET_Y | CBM_FLAG_C | CBM_FLAG_Z | CBM_FLAG_V | CBM_FLAG_N;
   return CbmResultToFac(Cpu);
}

static CBM_FLOAT_FN CbmFloatResult CbmFDivT(CbmCpu *Cpu)
{
   Cpu->Set = 0;
   return CbmFDivBody(Cpu);
}

// ---- FIN and what it calls ----

// $BC0C MOVAF: ARG = FAC, rounded
static CBM_FLOAT_FN CbmFloatResult CbmMovAF(CbmCpu *Cpu)
{
   if (CbmRoundFac(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   uint8_t *Zp = Cpu->Zp;
   for (int X = 6; X; X--) Zp[0x68 + X] = Zp[0x60 + X];
   Zp[0x70] = 0;
   Cpu->A = Zp[0x61];
   Cpu->X = 0;
   CbmFlags(Cpu, CBM_FLAG_N | CBM_FLAG_Z, CBM_FLAG_Z);
   Cpu->Set |= CBM_SET_A | CBM_SET_X;
   return CbmFloat_Done;
}

// $BC3C: FAC = A, as an unsigned byte
static CBM_FLOAT_FN void CbmFloatByte(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   Zp[0x62] = Cpu->A;
   CbmLda(Cpu, 0);
   Zp[0x63] = 0;
   CbmLdx(Cpu, 0x88);
   CbmLda(Cpu, Zp[0x62]);
   CbmEorA(Cpu, 0xff);
   Cpu->A = CbmRol(Cpu, Cpu->A);
   CbmLda(Cpu, 0);
   Zp[0x65] = 0;
   Zp[0x64] = 0;
   Zp[0x61] = Cpu->X;
   Zp[0x70] = 0;
   Zp[0x66] = 0;
   if (!CbmC(Cpu)) CbmNegateFac(Cpu);  // $B8D2
   CbmNormalize(Cpu);  // cannot overflow: the exponent only falls
}

// $BAE2 MUL10: FAC *= 10, as ARG = FAC, then ARG + 4 * FAC, then twice that
static CBM_FLOAT_FN CbmFloatResult CbmMul10(CbmCpu *Cpu)
{
   if (CbmMovAF(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   CbmLdx(Cpu, Cpu->A);
   if (CbmZ(Cpu)) return CbmFloat_Done;
   CbmFlag(Cpu, CBM_FLAG_C, false);
   CbmAdcA(Cpu, 2);
   if (CbmC(Cpu)) return CbmFloat_Native;
   CbmLdx(Cpu, 0);
   Cpu->Zp[0x6f] = 0;
   if (CbmFAddFromB877(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   Cpu->Zp[0x61] = CbmInc(Cpu, Cpu->Zp[0x61]);
   return CbmZ(Cpu) ? CbmFloat_Native : CbmFloat_Done;
}

// $BAFE DIV10: FAC /= 10, as ARG = FAC, FAC = 10 (MOVFM from $BAF9), then FDIVT
static CBM_FLOAT_FN CbmFloatResult CbmDiv10(CbmCpu *Cpu)
{
   static const uint8_t CBM_FLOAT_DATA Ten[5] = { 0x84, 0x20, 0x00, 0x00, 0x00 };  // the ROM's at $BAF9
   uint8_t *Zp = Cpu->Zp;
   if (CbmMovAF(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   CbmLda(Cpu, 0xf9);
   CbmLdy(Cpu, 0xba);
   CbmLdx(Cpu, 0);
   Zp[0x6f] = 0;
   Zp[0x22] = Cpu->A;
   Zp[0x23] = Cpu->Y;
   static const uint8_t CBM_FLOAT_DATA To[5] = { 0x61, 0x66, 0x63, 0x64, 0x65 };
   for (int Y = 4; Y >= 0; Y--) {
      CbmLdy(Cpu, Y);
      CbmLda(Cpu, Ten[Y]);
      Zp[To[Y]] = Cpu->A;
      if (Y == 1) {
         CbmLda(Cpu, Cpu->A | 0x80);
         Zp[0x62] = Cpu->A;
      }
   }
   Zp[0x70] = Cpu->Y;
   return CbmFDivBody(Cpu);
}

// The ROM's CHRGET, as the KERNAL copies it to $73 from $E3A2; $7A/$7B is TXTPTR
static const uint8_t CBM_FLOAT_DATA CbmChrgetCode[24] = {
   0xe6, 0x7a, 0xd0, 0x02, 0xe6, 0x7b, 0xad, 0x00, 0x00, 0xc9, 0x3a, 0xb0,
   0x0a, 0xc9, 0x20, 0xf0, 0xef, 0x38, 0xe9, 0x30, 0x38, 0xe9, 0xd0, 0x60,
};

// CHRGET in zero page is the ROM's, TXTPTR aside
static inline CBM_FLOAT_FN bool CbmStockChrget(const uint8_t *Zp)
{
   for (unsigned i = 0; i < sizeof CbmChrgetCode; i++)
      if (i != 7 && i != 8 && Zp[0x73 + i] != CbmChrgetCode[i]) return false;
   return true;
}

static inline CBM_FLOAT_FN uint16_t CbmTxtPtr(const CbmCpu *Cpu) { return Cpu->Zp[0x7a] | Cpu->Zp[0x7b] << 8; }

// The text byte at TXTPTR, or false past the end of what Text holds
static CBM_FLOAT_FN bool CbmTextAt(const CbmCpu *Cpu, CbmText *Text, uint16_t Start, uint8_t *Value)
{
   unsigned At = (uint16_t)(CbmTxtPtr(Cpu) - Start);
   if (At >= Text->Len) return false;
   if (At + 1 > Text->Used) Text->Used = At + 1;
   *Value = Text->Bytes[At];
   return true;
}

// $0079 CHRGOT: A = the byte at TXTPTR, skipping spaces; C clear for a digit, Z for 0 or ':'
static CBM_FLOAT_FN bool CbmChrgot(CbmCpu *Cpu, CbmText *Text, uint16_t Start)
{
   uint8_t Byte;
   for (;;) {
      if (!CbmTextAt(Cpu, Text, Start, &Byte)) return false;
      CbmLda(Cpu, Byte);
      CbmCmp(Cpu, Cpu->A, 0x3a);
      if (CbmC(Cpu)) return true;
      CbmCmp(Cpu, Cpu->A, 0x20);
      if (!CbmZ(Cpu)) break;
      Cpu->Zp[0x7a] = CbmInc(Cpu, Cpu->Zp[0x7a]);  // $0073
      if (CbmZ(Cpu)) Cpu->Zp[0x7b] = CbmInc(Cpu, Cpu->Zp[0x7b]);
   }
   CbmFlag(Cpu, CBM_FLAG_C, true);
   CbmSbcA(Cpu, 0x30);
   CbmFlag(Cpu, CBM_FLAG_C, true);
   CbmSbcA(Cpu, 0xd0);
   return true;
}

// $0073 CHRGET: advance TXTPTR, then CHRGOT
static CBM_FLOAT_FN bool CbmChrget(CbmCpu *Cpu, CbmText *Text, uint16_t Start)
{
   Cpu->Zp[0x7a] = CbmInc(Cpu, Cpu->Zp[0x7a]);
   if (CbmZ(Cpu)) Cpu->Zp[0x7b] = CbmInc(Cpu, Cpu->Zp[0x7b]);
   return CbmChrgot(Cpu, Text, Start);
}

// $BCF3 FIN: digits, an optional point, an optional E and signed exponent. Each digit is
// FAC = FAC * 10 + digit; the exponent, less the digits after the point, is then applied one
// MUL10 or DIV10 at a time.
static CBM_FLOAT_FN CbmFloatResult CbmFin(CbmCpu *Cpu, CbmText *Text)
{
   uint8_t *Zp = Cpu->Zp;
   Cpu->Set = 0;
   Text->Used = 0;
   if (!CbmStockChrget(Zp)) return CbmFloat_Native;
   const uint16_t Start = CbmTxtPtr(Cpu);

   // What the caller's CHRGET or CHRGOT left: A, and C clear for a digit
   uint8_t Byte;
   if (!CbmTextAt(Cpu, Text, Start, &Byte)) return CbmFloat_MoreText;
   Cpu->A = Byte;
   Cpu->P = Byte >= '0' && Byte <= '9' ? Cpu->P & ~CBM_FLAG_C : Cpu->P | CBM_FLAG_C;

   CbmLdy(Cpu, 0);
   for (int X = 10; X >= 0; X--) Zp[0x5d + X] = 0;
   CbmLdx(Cpu, 0xff);
   uint8_t Digit;
   if (!CbmC(Cpu)) goto AddDigit;
   CbmCmp(Cpu, Cpu->A, '-');
   if (CbmZ(Cpu)) Zp[0x67] = Cpu->X;
   else {
      CbmCmp(Cpu, Cpu->A, '+');
      if (!CbmZ(Cpu)) goto NotSign;
   }
Next:  // $BD0A
   if (!CbmChrget(Cpu, Text, Start)) return CbmFloat_MoreText;
   if (!CbmC(Cpu)) goto AddDigit;
NotSign:  // $BD0F
   CbmCmp(Cpu, Cpu->A, '.');
   if (CbmZ(Cpu)) {  // $BD41: a second point ends the number
      Zp[0x5f] = CbmRor(Cpu, Zp[0x5f]);
      CbmBit(Cpu, Zp[0x5f]);
      if (!(Cpu->P & CBM_FLAG_V)) goto Next;
      goto Scale;
   }
   CbmCmp(Cpu, Cpu->A, 'E');
   if (!CbmZ(Cpu)) goto Scale;
   if (!CbmChrget(Cpu, Text, Start)) return CbmFloat_MoreText;
   if (!CbmC(Cpu)) goto ExponentDigit;
   CbmCmp(Cpu, Cpu->A, 0xab);  // the `-` token
   if (CbmZ(Cpu)) goto ExponentMinus;
   CbmCmp(Cpu, Cpu->A, '-');
   if (CbmZ(Cpu)) goto ExponentMinus;
   CbmCmp(Cpu, Cpu->A, 0xaa);  // the `+` token
   if (CbmZ(Cpu)) goto ExponentNext;
   CbmCmp(Cpu, Cpu->A, '+');
   if (CbmZ(Cpu)) goto ExponentNext;
   goto ExponentEnd;
ExponentMinus:  // $BD2E
   Zp[0x60] = CbmRor(Cpu, Zp[0x60]);
ExponentNext:  // $BD30
   if (!CbmChrget(Cpu, Text, Start)) return CbmFloat_MoreText;
   if (!CbmC(Cpu)) goto ExponentDigit;
ExponentEnd:  // $BD35
   CbmBit(Cpu, Zp[0x60]);
   if (!CbmN(Cpu)) goto Scale;
   CbmLda(Cpu, 0);
   CbmFlag(Cpu, CBM_FLAG_C, true);
   CbmSbcA(Cpu, Zp[0x5e]);
   goto ScaleBy;
Scale:  // $BD47
   CbmLda(Cpu, Zp[0x5e]);
ScaleBy:  // $BD49
   CbmFlag(Cpu, CBM_FLAG_C, true);
   CbmSbcA(Cpu, Zp[0x5d]);
   Zp[0x5e] = Cpu->A;
   if (!CbmZ(Cpu)) {
      if (CbmN(Cpu)) {
         do {
            if (CbmDiv10(Cpu) != CbmFloat_Done) return CbmFloat_Native;
            Zp[0x5e] = CbmInc(Cpu, Zp[0x5e]);
         } while (!CbmZ(Cpu));
      }
      else {
         do {
            if (CbmMul10(Cpu) != CbmFloat_Done) return CbmFloat_Native;
            Zp[0x5e] = CbmDec(Cpu, Zp[0x5e]);
         } while (!CbmZ(Cpu));
      }
   }
   CbmLda(Cpu, Zp[0x67]);  // $BD62
   if (!CbmN(Cpu)) return CbmFloat_Done;
   CbmLda(Cpu, Zp[0x61]);  // $BFB4 NEGOP
   if (CbmZ(Cpu)) return CbmFloat_Done;
   CbmLda(Cpu, Zp[0x66]);
   CbmEorA(Cpu, 0xff);
   Zp[0x66] = Cpu->A;
   return CbmFloat_Done;

AddDigit:  // $BD6A
   Digit = Cpu->A;  // PHA
   CbmBit(Cpu, Zp[0x5f]);
   if (CbmN(Cpu)) Zp[0x5d] = CbmInc(Cpu, Zp[0x5d]);
   if (CbmMul10(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   CbmLda(Cpu, Digit);  // PLA
   CbmFlag(Cpu, CBM_FLAG_C, true);
   CbmSbcA(Cpu, 0x30);
   Digit = Cpu->A;  // $BD7E: PHA
   if (CbmMovAF(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   CbmLda(Cpu, Digit);  // PLA
   CbmFloatByte(Cpu);
   CbmLda(Cpu, Zp[0x6e]);
   CbmEorA(Cpu, Zp[0x66]);
   Zp[0x6f] = Cpu->A;
   CbmLdx(Cpu, Zp[0x61]);
   if (CbmFAddBody(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   goto Next;

ExponentDigit:  // $BD91
   CbmLda(Cpu, Zp[0x5e]);
   CbmCmp(Cpu, Cpu->A, 10);
   if (CbmC(Cpu)) {
      CbmLda(Cpu, 0x64);
      CbmBit(Cpu, Zp[0x60]);
      if (!CbmN(Cpu)) return CbmFloat_Native;  // $B97E ?OVERFLOW ERROR
   }
   else {
      Cpu->A = CbmAsl(Cpu, Cpu->A);
      Cpu->A = CbmAsl(Cpu, Cpu->A);
      CbmFlag(Cpu, CBM_FLAG_C, false);
      CbmAdcA(Cpu, Zp[0x5e]);
      Cpu->A = CbmAsl(Cpu, Cpu->A);
      CbmFlag(Cpu, CBM_FLAG_C, false);
      CbmLdy(Cpu, 0);
      if (!CbmTextAt(Cpu, Text, Start, &Byte)) return CbmFloat_MoreText;
      CbmAdcA(Cpu, Byte);
      CbmFlag(Cpu, CBM_FLAG_C, true);
      CbmSbcA(Cpu, 0x30);
   }
   Zp[0x5e] = Cpu->A;
   goto ExponentNext;
}

// ---- FIN, remembered ----
//
// BASIC parses a constant again each time a line runs. FIN's result depends only on what it
// reads: the text, $68 and CHRGET (cbm-float.test.js checks this against the ROM). So a slot
// keyed by TXTPTR holds the text a run read and what it left, and a later call on the same
// text replays it. The text is compared on every call, so an edited or reloaded program
// needs no flush. Which of CbmFinOut a run wrote is found by running it a second time on that
// zero page with those bytes inverted: a byte that comes out the same both times was written.
#define CBM_FIN_MEMO_TEXT   24
#define CBM_FIN_MEMO_SLOTS  64

static const uint8_t CBM_FLOAT_DATA CbmFinOut[] = {
   0x22, 0x23, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x56, 0x5d, 0x5e, 0x5f, 0x60, 0x61, 0x62,
   0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f, 0x70,
};
#define CBM_FIN_OUTS  (sizeof CbmFinOut)

typedef struct {
   uint8_t Used;  // text bytes the run read; 0 for an empty slot
   uint8_t In68, Advance, A, X, Y, P;
   uint16_t Start, Set;
   uint32_t Written;  // bit i: the run wrote CbmFinOut[i]
   uint8_t Out[CBM_FIN_OUTS];
   uint8_t Text[CBM_FIN_MEMO_TEXT];
} CbmFinMemoSlot;

typedef struct {
   CbmFinMemoSlot Slot[CBM_FIN_MEMO_SLOTS];
   uint32_t Hits;
} CbmFinMemo;

static CBM_FLOAT_FN CbmFloatResult CbmFinMemoized(CbmCpu *Cpu, CbmText *Text, CbmFinMemo *Memo)
{
   uint8_t *Zp = Cpu->Zp;
   const uint16_t Start = CbmTxtPtr(Cpu);
   CbmFinMemoSlot *S = &Memo->Slot[(Start ^ Start >> 6) % CBM_FIN_MEMO_SLOTS];
   if (S->Used && S->Start == Start && S->In68 == Zp[0x68] && S->Used <= Text->Len &&
       !memcmp(S->Text, Text->Bytes, S->Used) && CbmStockChrget(Zp))
   {
      for (unsigned i = 0; i < CBM_FIN_OUTS; i++)
         if (S->Written & 1u << i) Zp[CbmFinOut[i]] = S->Out[i];
      const uint16_t End = (uint16_t)(Start + S->Advance);
      Zp[0x7a] = (uint8_t)End;
      Zp[0x7b] = (uint8_t)(End >> 8);
      Cpu->A = S->A;
      Cpu->X = S->X;
      Cpu->Y = S->Y;
      Cpu->P = (uint8_t)((Cpu->P & ~S->Set) | (S->P & S->Set & 0xff));
      Cpu->Set = S->Set;
      Text->Used = S->Used;
      Memo->Hits++;
      return CbmFloat_Done;
   }

   CbmCpu Other = *Cpu;
   const CbmFloatResult Result = CbmFin(Cpu, Text);
   if (Result != CbmFloat_Done || Text->Used > CBM_FIN_MEMO_TEXT) return Result;
   for (unsigned i = 0; i < CBM_FIN_OUTS; i++)
      if (CbmFinOut[i] != 0x68) Other.Zp[CbmFinOut[i]] ^= 0xff;
   CbmText Again = { Text->Bytes, Text->Len, 0 };
   if (CbmFin(&Other, &Again) != CbmFloat_Done) return Result;

   S->Used = (uint8_t)Text->Used;
   S->Start = Start;
   S->In68 = Other.Zp[0x68];
   memcpy(S->Text, Text->Bytes, S->Used);
   S->Written = 0;
   for (unsigned i = 0; i < CBM_FIN_OUTS; i++)
   {
      S->Out[i] = Zp[CbmFinOut[i]];
      if (Other.Zp[CbmFinOut[i]] == S->Out[i]) S->Written |= 1u << i;
   }
   S->Advance = (uint8_t)(CbmTxtPtr(Cpu) - Start);
   S->A = Cpu->A;
   S->X = Cpu->X;
   S->Y = Cpu->Y;
   S->P = Cpu->P;
   S->Set = Cpu->Set;
   return Result;
}

// ---- the entries that take a float in memory, at A/Y ----

// Byte I of the five at Ptr: from the zero page as it now is, or from Mem, the five bytes the
// cartridge read at Ptr. CONUPK can be pointed into the zero page it writes.
static inline CBM_FLOAT_FN uint8_t CbmOperand(const CbmCpu *Cpu, uint16_t Ptr, const uint8_t Mem[5], int I)
{
   uint16_t At = Ptr + I;
   return At < 0x100 ? Cpu->Zp[At] : Mem[I];
}

// $BA8C CONUPK: ARG = the float at A/Y
static CBM_FLOAT_FN void CbmConupk(CbmCpu *Cpu, const uint8_t Mem[5])
{
   uint8_t *Zp = Cpu->Zp;
   Zp[0x22] = Cpu->A;
   Zp[0x23] = Cpu->Y;
   const uint16_t Ptr = Zp[0x22] | Zp[0x23] << 8;
   if ((uint16_t)(Ptr + 4) >= 0x104) {  // none of it in the zero page: no byte read is one written
      Zp[0x69] = Mem[0];
      Zp[0x6e] = Mem[1];
      Zp[0x6f] = Mem[1] ^ Zp[0x66];
      Zp[0x6a] = Mem[1] | 0x80;
      Zp[0x6b] = Mem[2];
      Zp[0x6c] = Mem[3];
      Zp[0x6d] = Mem[4];
      Cpu->Y = 0;
      CbmLda(Cpu, Zp[0x61]);
      Cpu->Set |= CBM_SET_Y;
      return;
   }
   for (int Y = 4; Y >= 0; Y--) {
      CbmLdy(Cpu, Y);
      CbmLda(Cpu, CbmOperand(Cpu, Ptr, Mem, Y));
      Zp[Y == 0 ? 0x69 : Y == 1 ? 0x6e : 0x69 + Y] = Cpu->A;
      if (Y == 1) {
         CbmEorA(Cpu, Zp[0x66]);
         Zp[0x6f] = Cpu->A;
         CbmLda(Cpu, Zp[0x6e]);
         CbmLda(Cpu, Cpu->A | 0x80);
         Zp[0x6a] = Cpu->A;
      }
   }
   CbmLda(Cpu, Zp[0x61]);
}

// FADD $B867, FSUB $B850, FMULT $BA28, FDIV $BB0F: CONUPK, then the routine. Mem is the five
// bytes at A/Y, as the CPU sees them.
static CBM_FLOAT_FN CbmFloatResult CbmFAdd(CbmCpu *Cpu, const uint8_t Mem[5])
{
   Cpu->Set = 0;
   CbmConupk(Cpu, Mem);
   return CbmFAddBody(Cpu);
}

static CBM_FLOAT_FN CbmFloatResult CbmFSub(CbmCpu *Cpu, const uint8_t Mem[5])
{
   Cpu->Set = 0;
   CbmConupk(Cpu, Mem);
   return CbmFSubBody(Cpu);
}

static CBM_FLOAT_FN CbmFloatResult CbmFMult(CbmCpu *Cpu, const uint8_t Mem[5])
{
   Cpu->Set = 0;
   CbmConupk(Cpu, Mem);
   return CbmFMultBody(Cpu);
}

static CBM_FLOAT_FN CbmFloatResult CbmFDiv(CbmCpu *Cpu, const uint8_t Mem[5])
{
   Cpu->Set = 0;
   CbmConupk(Cpu, Mem);
   return CbmFDivBody(Cpu);
}

// $BC31: A = $FF if the carry ROL A shifts out is set, else 1
static CBM_FLOAT_FN void CbmSignOfCarry(CbmCpu *Cpu)
{
   Cpu->A = CbmRol(Cpu, Cpu->A);
   CbmLda(Cpu, 0xff);
   if (!CbmC(Cpu)) CbmLda(Cpu, 1);
}

// $BC5B FCOMP: compare FAC with the float at A/Y. A = 0 if equal, 1 if FAC is larger, $FF if
// smaller.
static CBM_FLOAT_FN void CbmFComp(CbmCpu *Cpu, const uint8_t Mem[5])
{
   uint8_t *Zp = Cpu->Zp;
   Zp[0x24] = Cpu->A;
   Zp[0x25] = Cpu->Y;
   const uint16_t Ptr = Zp[0x24] | Zp[0x25] << 8;
   CbmLdy(Cpu, 0);
   CbmLda(Cpu, CbmOperand(Cpu, Ptr, Mem, 0));
   CbmLdy(Cpu, 1);
   CbmLdx(Cpu, Cpu->A);
   if (CbmZ(Cpu)) {  // $BC2B SIGN: the float in memory is 0
      CbmLda(Cpu, Zp[0x61]);
      if (CbmZ(Cpu)) return;
      CbmLda(Cpu, Zp[0x66]);
      CbmSignOfCarry(Cpu);
      return;
   }
   CbmLda(Cpu, CbmOperand(Cpu, Ptr, Mem, 1));
   CbmEorA(Cpu, Zp[0x66]);
   if (CbmN(Cpu)) {  // $BC2F: the signs differ
      CbmLda(Cpu, Zp[0x66]);
      CbmSignOfCarry(Cpu);
      return;
   }
   CbmCmp(Cpu, Cpu->X, Zp[0x61]);
   if (!CbmZ(Cpu)) goto Differ;
   CbmLda(Cpu, CbmOperand(Cpu, Ptr, Mem, 1));
   CbmLda(Cpu, Cpu->A | 0x80);
   CbmCmp(Cpu, Cpu->A, Zp[0x62]);
   if (!CbmZ(Cpu)) goto Differ;
   for (int Y = 2; Y <= 3; Y++) {
      CbmLdy(Cpu, Y);
      CbmLda(Cpu, CbmOperand(Cpu, Ptr, Mem, Y));
      CbmCmp(Cpu, Cpu->A, Zp[0x61 + Y]);
      if (!CbmZ(Cpu)) goto Differ;
   }
   CbmLdy(Cpu, 4);
   CbmLda(Cpu, 0x7f);
   CbmCmp(Cpu, Cpu->A, Zp[0x70]);
   CbmLda(Cpu, CbmOperand(Cpu, Ptr, Mem, 4));
   CbmSbcA(Cpu, Zp[0x65]);
   if (CbmZ(Cpu)) return;
Differ:  // $BC92
   {
      bool Carry = CbmC(Cpu);
      CbmLda(Cpu, Zp[0x66]);
      if (Carry) CbmEorA(Cpu, 0xff);
      CbmSignOfCarry(Cpu);
   }
}

// ---- FAC to integer ----

// $BC9B QINT: FAC's integer part, as a signed 32-bit number in $62-$65
static CBM_FLOAT_FN void CbmQintBody(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   CbmLda(Cpu, Zp[0x61]);
   if (CbmZ(Cpu)) {
      Zp[0x62] = Zp[0x63] = Zp[0x64] = Zp[0x65] = Cpu->A;
      CbmLdy(Cpu, Cpu->A);
      return;
   }
   CbmFlag(Cpu, CBM_FLAG_C, true);
   CbmSbcA(Cpu, 0xa0);
   CbmBit(Cpu, Zp[0x66]);
   if (CbmN(Cpu)) {  // negative: complement the mantissa, and shift in ones
      CbmLdx(Cpu, Cpu->A);
      CbmLda(Cpu, 0xff);
      Zp[0x68] = Cpu->A;
      CbmNegate(Cpu, false);
      CbmLda(Cpu, Cpu->X);
   }
   CbmLdx(Cpu, 0x61);
   CbmCmp(Cpu, Cpu->A, 0xf9);
   if (!CbmN(Cpu)) {  // $BCBB: under a byte to shift
      CbmLdy(Cpu, Cpu->A);
      CbmLda(Cpu, Zp[0x66]);
      CbmLda(Cpu, Cpu->A & 0x80);
      Zp[0x62] = CbmLsr(Cpu, Zp[0x62]);
      CbmLda(Cpu, Cpu->A | Zp[0x62]);
      Zp[0x62] = Cpu->A;
      CbmShiftBits(Cpu, 0x61, true);
   }
   else CbmShift(Cpu, 0x61);
   Zp[0x68] = Cpu->Y;
}

static CBM_FLOAT_FN CbmFloatResult CbmQint(CbmCpu *Cpu)
{
   Cpu->Set = 0;
   CbmQintBody(Cpu);
   return CbmFloat_Done;
}

// $B1BF AYINT: QINT for -32768 to 32767, in $64-$65. FAC from $90 up must be exactly -32768,
// which FCOMP checks against the ROM's constant at $B1A5.
static CBM_FLOAT_FN CbmFloatResult CbmAyint(CbmCpu *Cpu)
{
   static const uint8_t CBM_FLOAT_DATA Minus32768[5] = { 0x90, 0x80, 0x00, 0x00, 0x00 };
   Cpu->Set = 0;
   CbmLda(Cpu, Cpu->Zp[0x61]);
   CbmCmp(Cpu, Cpu->A, 0x90);
   if (CbmC(Cpu)) {
      CbmLda(Cpu, 0xa5);
      CbmLdy(Cpu, 0xb1);
      CbmFComp(Cpu, Minus32768);
      if (!CbmZ(Cpu)) return CbmFloat_Native;  // $B248 ?ILLEGAL QUANTITY ERROR
   }
   CbmQintBody(Cpu);
   return CbmFloat_Done;
}

// ---- POLY, LOG, SIN and COS, and the moves and steps they take ----

// The constants LOG and SIN take from the ROMs: BASIC's $B9BC-$B9E9 (1, LOG's table, SQR(.5),
// SQR(2), -.5, LN 2) and the KERNAL's $E2E0-$E30D (pi/2, 2pi, .25, SIN's table)
static const uint8_t CBM_FLOAT_DATA CbmLogConstants[46] = {
   0x81, 0x00, 0x00, 0x00, 0x00, 0x03, 0x7f, 0x5e, 0x56, 0xcb, 0x79, 0x80, 0x13, 0x9b, 0x0b, 0x64,
   0x80, 0x76, 0x38, 0x93, 0x16, 0x82, 0x38, 0xaa, 0x3b, 0x20, 0x80, 0x35, 0x04, 0xf3, 0x34, 0x81,
   0x35, 0x04, 0xf3, 0x34, 0x80, 0x80, 0x00, 0x00, 0x00, 0x80, 0x31, 0x72, 0x17, 0xf8,
};
static const uint8_t CBM_FLOAT_DATA CbmSinConstants[46] = {
   0x81, 0x49, 0x0f, 0xda, 0xa2, 0x83, 0x49, 0x0f, 0xda, 0xa2, 0x7f, 0x00, 0x00, 0x00, 0x00, 0x05,
   0x84, 0xe6, 0x1a, 0x2d, 0x1b, 0x86, 0x28, 0x07, 0xfb, 0xf8, 0x87, 0x99, 0x68, 0x89, 0x01, 0x87,
   0x23, 0x35, 0xdf, 0xe1, 0x86, 0xa5, 0x5d, 0xe7, 0x28, 0x83, 0x49, 0x0f, 0xda, 0xa2,
};

// A byte the ROM reads at Addr: the zero page as it now is, the constants above, else memory
static inline CBM_FLOAT_FN bool CbmRead(const CbmCpu *Cpu, uint16_t Addr, uint8_t *Value)
{
   if (Addr < 0x100) *Value = Cpu->Zp[Addr];
   else if ((uint16_t)(Addr - 0xb9bc) < sizeof CbmLogConstants) *Value = CbmLogConstants[Addr - 0xb9bc];
   else if ((uint16_t)(Addr - 0xe2e0) < sizeof CbmSinConstants) *Value = CbmSinConstants[Addr - 0xe2e0];
   else if ((uint16_t)(Addr - 0xbf11) < 5) *Value = Addr == 0xbf11 ? 0x80 : 0;  // FADDH's 0.5
   else return Cpu->Peek && Cpu->Peek(Addr, Value);
   return true;
}

// The five bytes at A/Y, as CbmConupk takes them: it reads those in the zero page itself
static CBM_FLOAT_FN bool CbmFetch(const CbmCpu *Cpu, uint8_t Mem[5])
{
   const uint16_t At = (uint16_t)(Cpu->A | Cpu->Y << 8);
   for (int i = 0; i < 5; i++) {
      const uint16_t Addr = (uint16_t)(At + i);
      Mem[i] = 0;
      if (Addr >= 0x100 && !CbmRead(Cpu, Addr, &Mem[i])) return false;
   }
   return true;
}

typedef CbmFloatResult (*CbmBody)(CbmCpu *Cpu);

// LDA #Lo, LDY #Hi, then CONUPK and Body: FADD, FSUB, FMULT or FDIV of the float there
static CBM_FLOAT_FN CbmFloatResult CbmWithFloatAt(CbmCpu *Cpu, uint8_t Lo, uint8_t Hi, CbmBody Body)
{
   CbmLda(Cpu, Lo);
   CbmLdy(Cpu, Hi);
   uint8_t Mem[5];
   if (!CbmFetch(Cpu, Mem)) return CbmFloat_Native;
   CbmConupk(Cpu, Mem);
   return Body(Cpu);
}

// $BBA2 MOVFM: FAC = the float at A/Y
static CBM_FLOAT_FN CbmFloatResult CbmMovFM(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   static const uint8_t CBM_FLOAT_DATA To[5] = { 0x61, 0x66, 0x63, 0x64, 0x65 };
   Zp[0x22] = Cpu->A;
   Zp[0x23] = Cpu->Y;
   const uint16_t Ptr = (uint16_t)(Zp[0x22] | Zp[0x23] << 8);
   uint8_t Value = 0;
   for (int Y = 4; Y >= 0; Y--) {
      if (!CbmRead(Cpu, (uint16_t)(Ptr + Y), &Value)) return CbmFloat_Native;
      Zp[To[Y]] = Value;
      if (Y == 1) Zp[0x62] = Value | 0x80;
   }
   Zp[0x70] = 0;
   Cpu->A = Value;
   Cpu->Y = 0;
   CbmFlags(Cpu, CBM_FLAG_N | CBM_FLAG_Z, CbmNZBits(Value));
   Cpu->Set |= CBM_SET_A | CBM_SET_Y;
   return CbmFloat_Done;
}

// $BBD4 MOVMF: the float at X/Y = FAC, rounded. POLY's stores are all to the zero page; one
// anywhere else is left to the ROM.
static CBM_FLOAT_FN CbmFloatResult CbmMovMF(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   const uint16_t Ptr = (uint16_t)(Cpu->X | Cpu->Y << 8);
   if (Ptr > 0xfb) return CbmFloat_Native;
   if (CbmRoundFac(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   Zp[0x22] = Cpu->X;
   Zp[0x23] = Cpu->Y;
   // In this order: Ptr may point into FAC
   Zp[Ptr + 4] = Zp[0x65];
   Zp[Ptr + 3] = Zp[0x64];
   Zp[Ptr + 2] = Zp[0x63];
   Zp[Ptr + 1] = (Zp[0x66] | 0x7f) & Zp[0x62];
   const uint8_t A = Zp[Ptr] = Zp[0x61];
   Zp[0x70] = 0;
   Cpu->A = A;
   Cpu->Y = 0;
   CbmFlags(Cpu, CBM_FLAG_N | CBM_FLAG_Z, CbmNZBits(A));
   Cpu->Set |= CBM_SET_A | CBM_SET_Y;
   return CbmFloat_Done;
}

// $BBC7: MOVMF to $5C, past BIT $57A2, whose operand is $BBCA's LDX #$57 and whose V stays
static CBM_FLOAT_FN CbmFloatResult CbmMovMF5C(CbmCpu *Cpu)
{
   CbmLdx(Cpu, 0x5c);
   uint8_t Value;
   if (!CbmRead(Cpu, 0x57a2, &Value)) return CbmFloat_Native;
   CbmBit(Cpu, Value);
   CbmLdy(Cpu, 0);
   return CbmMovMF(Cpu);
}

// $BBCA: MOVMF to $57
static CBM_FLOAT_FN CbmFloatResult CbmMovMF57(CbmCpu *Cpu)
{
   CbmLdx(Cpu, 0x57);
   CbmLdy(Cpu, 0);
   return CbmMovMF(Cpu);
}

// $BFB4 NEGOP: FAC = -FAC, unless it is 0
static CBM_FLOAT_FN void CbmNegOp(CbmCpu *Cpu)
{
   CbmLda(Cpu, Cpu->Zp[0x61]);
   if (CbmZ(Cpu)) return;
   CbmLda(Cpu, Cpu->Zp[0x66]);
   CbmEorA(Cpu, 0xff);
   Cpu->Zp[0x66] = Cpu->A;
}

// $BCCC INT: FAC = INT(FAC)
static CBM_FLOAT_FN CbmFloatResult CbmInt(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   CbmLda(Cpu, Zp[0x61]);
   CbmCmp(Cpu, Cpu->A, 0xa0);
   if (CbmC(Cpu)) return CbmFloat_Done;
   CbmQintBody(Cpu);
   Zp[0x70] = Cpu->Y;
   CbmLda(Cpu, Zp[0x66]);
   Zp[0x66] = Cpu->Y;
   CbmEorA(Cpu, 0x80);
   Cpu->A = CbmRol(Cpu, Cpu->A);
   CbmLda(Cpu, 0xa0);
   Zp[0x61] = Cpu->A;
   CbmLda(Cpu, Zp[0x65]);
   Zp[0x07] = Cpu->A;
   if (!CbmC(Cpu)) CbmNegateFac(Cpu);  // $B8D2
   return CbmNormalize(Cpu);
}

// $BD7E: FAC += A, an unsigned byte
static CBM_FLOAT_FN CbmFloatResult CbmAddByte(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   const uint8_t Value = Cpu->A;  // PHA
   if (CbmMovAF(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   CbmLda(Cpu, Value);  // PLA
   CbmFloatByte(Cpu);
   CbmLda(Cpu, Zp[0x6e]);
   CbmEorA(Cpu, Zp[0x66]);
   Zp[0x6f] = Cpu->A;
   CbmLdx(Cpu, Zp[0x61]);
   return CbmFAddBody(Cpu);
}

// $E05D, POLY2 past its STA $71, STY $72: Horner's rule in x = FAC on the table at ($71), its
// count less one, then the coefficients, highest power first
static CBM_FLOAT_FN CbmFloatResult CbmPoly2Body(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   if (CbmMovMF5C(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   uint8_t Value;
   if (!CbmRead(Cpu, (uint16_t)((Zp[0x71] | Zp[0x72] << 8) + Cpu->Y), &Value)) return CbmFloat_Native;
   CbmLda(Cpu, Value);
   Zp[0x67] = Cpu->A;
   CbmLdy(Cpu, Zp[0x71]);
   CbmLdy(Cpu, Cpu->Y + 1);
   CbmLda(Cpu, Cpu->Y);
   if (CbmZ(Cpu)) Zp[0x72] = CbmInc(Cpu, Zp[0x72]);
   Zp[0x71] = Cpu->A;
   CbmLdy(Cpu, Zp[0x72]);
   for (;;) {  // $E070
      uint8_t Mem[5];
      if (!CbmFetch(Cpu, Mem)) return CbmFloat_Native;
      CbmConupk(Cpu, Mem);
      if (CbmFMultBody(Cpu) != CbmFloat_Done) return CbmFloat_Native;
      CbmLda(Cpu, Zp[0x71]);
      CbmLdy(Cpu, Zp[0x72]);
      CbmFlag(Cpu, CBM_FLAG_C, false);
      CbmAdcA(Cpu, 5);
      if (CbmC(Cpu)) CbmLdy(Cpu, Cpu->Y + 1);
      Zp[0x71] = Cpu->A;
      Zp[0x72] = Cpu->Y;
      if (!CbmFetch(Cpu, Mem)) return CbmFloat_Native;
      CbmConupk(Cpu, Mem);
      if (CbmFAddBody(Cpu) != CbmFloat_Done) return CbmFloat_Native;
      CbmLda(Cpu, 0x5c);
      CbmLdy(Cpu, 0);
      Zp[0x67] = CbmDec(Cpu, Zp[0x67]);
      if (CbmZ(Cpu)) return CbmFloat_Done;
   }
}

// $E043 POLY1: x * P(x^2), as POLY2 on x^2 times x
static CBM_FLOAT_FN CbmFloatResult CbmPoly1Body(CbmCpu *Cpu)
{
   Cpu->Zp[0x71] = Cpu->A;
   Cpu->Zp[0x72] = Cpu->Y;
   if (CbmMovMF57(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   if (CbmWithFloatAt(Cpu, 0x57, 0x00, CbmFMultBody) != CbmFloat_Done) return CbmFloat_Native;
   if (CbmPoly2Body(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   return CbmWithFloatAt(Cpu, 0x57, 0x00, CbmFMultBody);
}

static CBM_FLOAT_FN CbmFloatResult CbmPoly1(CbmCpu *Cpu)
{
   Cpu->Set = 0;
   return CbmPoly1Body(Cpu);
}

static CBM_FLOAT_FN CbmFloatResult CbmPoly2(CbmCpu *Cpu)
{
   Cpu->Set = 0;
   Cpu->Zp[0x71] = Cpu->A;
   Cpu->Zp[0x72] = Cpu->Y;
   return CbmPoly2Body(Cpu);
}

// $B9EA LOG: the exponent apart, the mantissa through POLY1, then times LN 2 by falling into
// FMULT. FAC <= 0 is ?ILLEGAL QUANTITY ERROR, which the ROM raises.
static CBM_FLOAT_FN CbmFloatResult CbmLog(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   Cpu->Set = 0;
   CbmLda(Cpu, Zp[0x61]);  // $BC2B SIGN
   if (CbmZ(Cpu)) return CbmFloat_Native;
   CbmLda(Cpu, Zp[0x66]);
   CbmSignOfCarry(Cpu);
   if (CbmN(Cpu)) return CbmFloat_Native;
   CbmLda(Cpu, Zp[0x61]);
   CbmSbcA(Cpu, 0x7f);
   const uint8_t Exponent = Cpu->A;  // PHA
   CbmLda(Cpu, 0x80);
   Zp[0x61] = Cpu->A;
   if (CbmWithFloatAt(Cpu, 0xd6, 0xb9, CbmFAddBody) != CbmFloat_Done ||
       CbmWithFloatAt(Cpu, 0xdb, 0xb9, CbmFDivBody) != CbmFloat_Done ||
       CbmWithFloatAt(Cpu, 0xbc, 0xb9, CbmFSubBody) != CbmFloat_Done)
      return CbmFloat_Native;
   CbmLda(Cpu, 0xc1);
   CbmLdy(Cpu, 0xb9);
   if (CbmPoly1Body(Cpu) != CbmFloat_Done ||
       CbmWithFloatAt(Cpu, 0xe0, 0xb9, CbmFAddBody) != CbmFloat_Done)
      return CbmFloat_Native;
   CbmLda(Cpu, Exponent);  // PLA
   if (CbmAddByte(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   return CbmWithFloatAt(Cpu, 0xe5, 0xb9, CbmFMultBody);
}

// $E26B SIN: FAC / 2pi less its integer part, folded into a quarter turn, then POLY1
static CBM_FLOAT_FN CbmFloatResult CbmSinBody(CbmCpu *Cpu)
{
   uint8_t *Zp = Cpu->Zp;
   if (CbmMovAF(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   CbmLda(Cpu, 0xe5);  // $BB07: FAC = ARG / 2pi
   CbmLdy(Cpu, 0xe2);
   CbmLdx(Cpu, Zp[0x6e]);
   Zp[0x6f] = Cpu->X;
   if (CbmMovFM(Cpu) != CbmFloat_Done || CbmFDivBody(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   if (CbmMovAF(Cpu) != CbmFloat_Done || CbmInt(Cpu) != CbmFloat_Done) return CbmFloat_Native;
   CbmLda(Cpu, 0);
   Zp[0x6f] = Cpu->A;
   if (CbmFSubBody(Cpu) != CbmFloat_Done ||
       CbmWithFloatAt(Cpu, 0xea, 0xe2, CbmFSubBody) != CbmFloat_Done)
      return CbmFloat_Native;
   CbmLda(Cpu, Zp[0x66]);
   const uint8_t Sign = Cpu->A;  // PHA
   bool Negate = !CbmN(Cpu);
   if (!Negate) {
      if (CbmWithFloatAt(Cpu, 0x11, 0xbf, CbmFAddBody) != CbmFloat_Done) return CbmFloat_Native;  // $B849
      CbmLda(Cpu, Zp[0x66]);
      if (!CbmN(Cpu)) {
         CbmLda(Cpu, Zp[0x12]);
         CbmEorA(Cpu, 0xff);
         Zp[0x12] = Cpu->A;
         Negate = true;
      }
   }
   if (Negate) CbmNegOp(Cpu);  // $E29D
   if (CbmWithFloatAt(Cpu, 0xea, 0xe2, CbmFAddBody) != CbmFloat_Done) return CbmFloat_Native;
   CbmLda(Cpu, Sign);  // PLA
   if (CbmN(Cpu)) CbmNegOp(Cpu);
   CbmLda(Cpu, 0xef);
   CbmLdy(Cpu, 0xe2);
   return CbmPoly1Body(Cpu);
}

static CBM_FLOAT_FN CbmFloatResult CbmSin(CbmCpu *Cpu)
{
   Cpu->Set = 0;
   return CbmSinBody(Cpu);
}

// $E264 COS: SIN(FAC + pi/2)
static CBM_FLOAT_FN CbmFloatResult CbmCos(CbmCpu *Cpu)
{
   Cpu->Set = 0;
   if (CbmWithFloatAt(Cpu, 0xe0, 0xe2, CbmFAddBody) != CbmFloat_Done) return CbmFloat_Native;
   return CbmSinBody(Cpu);
}

#endif
