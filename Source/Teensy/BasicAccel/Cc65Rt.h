// SPDX-License-Identifier: MIT
//
// cc65's runtime routines for 32-bit longs, answered in C for the 6502 in BasicEmu.h, through
// Cpu6502.h's hooks (CPU6502_HOOKS). Each port does what the routine does, byte for byte, in the
// same order, the stack page's leftovers included, and returns the cycles the routine takes on a
// real 6502, so a speed paced by counted cycles holds for cc65 programs too.
//
// A program links the runtime wherever it lands, so Cc65Rt.Entry holds where each routine is,
// and Cc65Rt.Sp, Sreg, Ptr1 and Tmp1 the zero page the program's runtime uses. A port declines
// (returns 0, nothing changed) where the routine would do something it does not cover: decimal
// mode for the routines with ADC or SBC, or an access that would reach I/O.
#ifndef CC65_RT_H
#define CC65_RT_H

typedef enum {
   Cc65Rt_None,
   Cc65Rt_Decsp4,     // sp -= 4
   Cc65Rt_Pusheax,    // push A/X/sreg as a long
   Cc65Rt_Ldeaxysp,   // A/X/sreg = the long at (sp),Y-3..Y
   Cc65Rt_Ldeaxi,     // A/X/sreg = the long at A/X
   Cc65Rt_Steaxysp,   // the long at (sp),Y..Y+3 = A/X/sreg
   Cc65Rt_Addysp1,    // sp += Y + 1
   Cc65Rt_Addysp,     // sp += Y
   Cc65Rt_Tosaddeax,  // A/X/sreg = the long on top of the stack + A/X/sreg, popped
   Cc65Rt_Tosandeax,  // AND
   Cc65Rt_Tosoreax,   // OR
   Cc65Rt_Tosxoreax,  // XOR
   Cc65Rt_Count
} Cc65RtId;

typedef struct {
   uint16_t Entry[Cc65Rt_Count];  // 0 where the program has no such routine
   uint8_t Sp, Sreg, Ptr1, Tmp1;
   uint32_t Calls[Cc65Rt_Count], Declined[Cc65Rt_Count];
} Cc65RtState;

static Cc65RtState Cc65Rt;

CPU6502_INLINE uint8_t Cc65RtNz(uint8_t P, uint8_t V)
{
   return (uint8_t)((P & ~(CPU6502_N | CPU6502_Z)) | (V & CPU6502_N) | (V ? 0 : CPU6502_Z));
}

// Not I/O: what a read or write of the page does is what the routine's own access would do
CPU6502_INLINE bool Cc65RtPlain(uint16_t Addr) { return BasicEmu.ReadMap[Addr >> 8] != NULL; }

// Addr..Addr+3 all plain, $FFFF wrapping
CPU6502_INLINE bool Cc65RtPlain4(uint16_t Addr) { return Cc65RtPlain(Addr) && Cc65RtPlain((uint16_t)(Addr + 3)); }

// (Base),Y for Y = First..First+3, the index wrapping as an 8-bit register does, all plain
CPU6502_INLINE bool Cc65RtPlainIy(uint16_t Base, uint8_t First)
{
   for (unsigned i = 0; i < 4; i++)
      if (!Cc65RtPlain((uint16_t)(Base + (uint8_t)(First + i)))) return false;
   return true;
}

CPU6502_INLINE uint16_t Cc65RtSp(void)
{
   return (uint16_t)(Cpu6502Read(Cc65Rt.Sp) | Cpu6502Read((uint8_t)(Cc65Rt.Sp + 1)) << 8);
}

// A taken branch's extra cycle where it lands on another page than the instruction after it
CPU6502_INLINE uint32_t Cc65RtCross(uint16_t Next, uint16_t Target) { return ((Next ^ Target) & 0xff00) ? 1 : 0; }

// (zp),Y's read from Base: a cycle more across a page
CPU6502_INLINE uint32_t Cc65RtIy(uint16_t Base, uint8_t Y) { return ((Base & 0xff) + Y > 0xff) ? 1 : 0; }

// RTS
CPU6502_INLINE uint32_t Cc65RtRts(Cpu6502 *R)
{
   Cpu6502PullPc(R);
   return 6;
}

// decsp4 at E: LDA sp / SEC / SBC #4 / STA sp / BCC E+10 / RTS / E+10: DEC sp+1 / RTS
static BASIC_EMU_FN uint32_t Cc65RtDecsp4(Cpu6502 *R, uint16_t E)
{
   const uint8_t Lo = Cpu6502Read(Cc65Rt.Sp), Res = (uint8_t)(Lo - 4);
   Cpu6502Write(Cc65Rt.Sp, Res);
   uint8_t P = (uint8_t)(R->P & ~(CPU6502_C | CPU6502_V));
   if (Lo >= 4) P |= CPU6502_C;
   if ((Lo ^ 4) & (Lo ^ Res) & 0x80) P |= CPU6502_V;
   uint32_t Cy = 3 + 2 + 2 + 3;
   if (Lo >= 4)
   {
      R->P = Cc65RtNz(P, Res);
      return Cy + 2 + Cc65RtRts(R);
   }
   const uint8_t Hi = (uint8_t)(Cpu6502Read((uint8_t)(Cc65Rt.Sp + 1)) - 1);
   Cpu6502Write((uint8_t)(Cc65Rt.Sp + 1), Hi);
   R->P = Cc65RtNz(P, Hi);
   return Cy + 3 + Cc65RtCross((uint16_t)(E + 9), (uint16_t)(E + 10)) + 5 + Cc65RtRts(R);
}

// pusheax at E: PHA / JSR decsp4 / LDY #3 / LDA sreg+1 / STA (sp),Y / DEY / LDA sreg /
// STA (sp),Y / DEY / TXA / STA (sp),Y / PLA / DEY / STA (sp),Y / RTS
static BASIC_EMU_FN uint32_t Cc65RtPusheax(Cpu6502 *R, uint16_t E)
{
   const uint16_t To = (uint16_t)(Cc65RtSp() - 4);
   if (!Cc65RtPlain4(To)) return 0;
   Cpu6502Push(R, R->A);
   Cpu6502Push(R, (uint8_t)((E + 3) >> 8));
   Cpu6502Push(R, (uint8_t)(E + 3));
   uint32_t Cy = 3 + 6 + Cc65RtDecsp4(R, Cc65Rt.Entry[Cc65Rt_Decsp4]);
   const uint8_t P = R->P;
   Cpu6502Write((uint16_t)(To + 3), Cpu6502Read((uint8_t)(Cc65Rt.Sreg + 1)));
   Cpu6502Write((uint16_t)(To + 2), Cpu6502Read(Cc65Rt.Sreg));
   Cpu6502Write((uint16_t)(To + 1), R->X);
   R->A = Cpu6502Pull(R);
   Cpu6502Write(To, R->A);
   R->Y = 0;
   R->P = Cc65RtNz(P, 0);
   return Cy + 2 + 3 + 6 + 2 + 3 + 6 + 2 + 2 + 6 + 4 + 2 + 6 + Cc65RtRts(R);
}

// ldeaxysp: LDA (sp),Y / STA sreg+1 / DEY / LDA (sp),Y / STA sreg / DEY / LDA (sp),Y / TAX /
// DEY / LDA (sp),Y / RTS
static BASIC_EMU_FN uint32_t Cc65RtLdeaxysp(Cpu6502 *R)
{
   const uint16_t Sp = Cc65RtSp();
   const uint8_t Y = R->Y;
   if (!Cc65RtPlainIy(Sp, (uint8_t)(Y - 3))) return 0;
   uint32_t Cy = 4 * 5 + 3 + 3 + 3 * 2 + 2;
   Cy += Cc65RtIy(Sp, Y) + Cc65RtIy(Sp, (uint8_t)(Y - 1)) + Cc65RtIy(Sp, (uint8_t)(Y - 2)) + Cc65RtIy(Sp, (uint8_t)(Y - 3));
   Cpu6502Write((uint8_t)(Cc65Rt.Sreg + 1), Cpu6502Read((uint16_t)(Sp + Y)));
   Cpu6502Write(Cc65Rt.Sreg, Cpu6502Read((uint16_t)(Sp + (uint8_t)(Y - 1))));
   R->X = Cpu6502Read((uint16_t)(Sp + (uint8_t)(Y - 2)));
   R->A = Cpu6502Read((uint16_t)(Sp + (uint8_t)(Y - 3)));
   R->Y = (uint8_t)(Y - 3);
   R->P = Cc65RtNz(R->P, R->A);
   return Cy + Cc65RtRts(R);
}

// ldeaxi: LDY #3 / STA ptr1 / STX ptr1+1 / LDA (ptr1),Y / DEY / STA sreg+1 / LDA (ptr1),Y /
// DEY / STA sreg / LDA (ptr1),Y / DEY / TAX / LDA (ptr1),Y / RTS
static BASIC_EMU_FN uint32_t Cc65RtLdeaxi(Cpu6502 *R)
{
   const uint16_t At = (uint16_t)(R->A | R->X << 8);
   if (!Cc65RtPlain4(At)) return 0;
   Cpu6502Write(Cc65Rt.Ptr1, R->A);
   Cpu6502Write((uint8_t)(Cc65Rt.Ptr1 + 1), R->X);
   uint32_t Cy = 2 + 3 + 3 + 4 * 5 + 3 * 2 + 3 + 3 + 2;
   for (uint8_t Y = 0; Y < 4; Y++) Cy += Cc65RtIy(At, Y);
   Cpu6502Write((uint8_t)(Cc65Rt.Sreg + 1), Cpu6502Read((uint16_t)(At + 3)));
   Cpu6502Write(Cc65Rt.Sreg, Cpu6502Read((uint16_t)(At + 2)));
   R->X = Cpu6502Read((uint16_t)(At + 1));
   R->A = Cpu6502Read(At);
   R->Y = 0;
   R->P = Cc65RtNz(R->P, R->A);
   return Cy + Cc65RtRts(R);
}

// steaxysp: STA (sp),Y / INY / PHA / TXA / STA (sp),Y / INY / LDA sreg / STA (sp),Y / INY /
// LDA sreg+1 / STA (sp),Y / PLA / RTS
static BASIC_EMU_FN uint32_t Cc65RtSteaxysp(Cpu6502 *R)
{
   const uint16_t Sp = Cc65RtSp();
   const uint8_t Y = R->Y;
   if (!Cc65RtPlainIy(Sp, Y)) return 0;
   Cpu6502Write((uint16_t)(Sp + Y), R->A);
   Cpu6502Push(R, R->A);
   Cpu6502Write((uint16_t)(Sp + (uint8_t)(Y + 1)), R->X);
   Cpu6502Write((uint16_t)(Sp + (uint8_t)(Y + 2)), Cpu6502Read(Cc65Rt.Sreg));
   Cpu6502Write((uint16_t)(Sp + (uint8_t)(Y + 3)), Cpu6502Read((uint8_t)(Cc65Rt.Sreg + 1)));
   R->A = Cpu6502Pull(R);
   R->Y = (uint8_t)(Y + 3);
   R->P = Cc65RtNz(R->P, R->A);
   return 6 + 2 + 3 + 2 + 6 + 2 + 3 + 6 + 2 + 3 + 6 + 4 + Cc65RtRts(R);
}

// addysp at E: PHA / CLC / TYA / ADC sp / STA sp / BCC E+11 / INC sp+1 / E+11: PLA / RTS
static BASIC_EMU_FN uint32_t Cc65RtAddysp(Cpu6502 *R, uint16_t E)
{
   Cpu6502Push(R, R->A);
   const uint8_t Lo = Cpu6502Read(Cc65Rt.Sp);
   const unsigned Sum = (unsigned)R->Y + Lo;
   const uint8_t Res = (uint8_t)Sum;
   Cpu6502Write(Cc65Rt.Sp, Res);
   uint8_t P = (uint8_t)(R->P & ~(CPU6502_C | CPU6502_V));
   if (Sum > 0xff) P |= CPU6502_C;
   if (~(R->Y ^ Lo) & (R->Y ^ Res) & 0x80) P |= CPU6502_V;
   uint32_t Cy = 3 + 2 + 2 + 3 + 3;
   if (Sum > 0xff)
   {
      Cpu6502Write((uint8_t)(Cc65Rt.Sp + 1), (uint8_t)(Cpu6502Read((uint8_t)(Cc65Rt.Sp + 1)) + 1));
      Cy += 2 + 5;
   }
   else Cy += 3 + Cc65RtCross((uint16_t)(E + 9), (uint16_t)(E + 11));
   R->A = Cpu6502Pull(R);
   R->P = Cc65RtNz(P, R->A);
   return Cy + 4 + Cc65RtRts(R);
}

// addysp1: INY, then addysp
static BASIC_EMU_FN uint32_t Cc65RtAddysp1(Cpu6502 *R, uint16_t E)
{
   R->Y++;
   return 2 + Cc65RtAddysp(R, (uint16_t)(E + 1));
}

// tosaddeax ([CLC] for ADC): LDY #0 / op (sp),Y / INY / STA tmp1 / TXA / op (sp),Y / TAX /
// INY / LDA sreg / op (sp),Y / STA sreg / INY / LDA sreg+1 / op (sp),Y / STA sreg+1 /
// LDA tmp1 / JMP addysp1
static BASIC_EMU_FN uint32_t Cc65RtTosOp(Cpu6502 *R, unsigned Id)
{
   const uint16_t Sp = Cc65RtSp();
   if (!Cc65RtPlain4(Sp)) return 0;
   uint8_t B[4], V[4] = { R->A, R->X, Cpu6502Read(Cc65Rt.Sreg), Cpu6502Read((uint8_t)(Cc65Rt.Sreg + 1)) };
   uint32_t Cy = 2 + 4 * 5 + 3 * 2 + 3 + 2 + 2 + 3 + 3 + 3 + 3 + 3 + 3;
   for (uint8_t Y = 0; Y < 4; Y++)
   {
      B[Y] = Cpu6502Read((uint16_t)(Sp + Y));
      Cy += Cc65RtIy(Sp, Y);
   }
   unsigned Carry = 0;
   for (int i = 0; i < 4; i++)
      switch (Id)
      {
         case Cc65Rt_Tosaddeax:
         {
            const unsigned S = (unsigned)V[i] + B[i] + Carry;
            V[i] = (uint8_t)S;
            Carry = S >> 8;
            break;
         }
         case Cc65Rt_Tosandeax: V[i] &= B[i]; break;
         case Cc65Rt_Tosoreax: V[i] |= B[i]; break;
         default: V[i] ^= B[i]; break;
      }
   if (Id == Cc65Rt_Tosaddeax) Cy += 2;
   Cpu6502Write(Cc65Rt.Tmp1, V[0]);
   R->X = V[1];
   Cpu6502Write(Cc65Rt.Sreg, V[2]);
   Cpu6502Write((uint8_t)(Cc65Rt.Sreg + 1), V[3]);
   R->A = Cpu6502Read(Cc65Rt.Tmp1);
   R->Y = 3;
   return Cy + Cc65RtAddysp1(R, Cc65Rt.Entry[Cc65Rt_Addysp1]);
}

// The routine Id at Target, the JSR's push done (Cpu6502HookRun's terms)
static BASIC_EMU_FN uint32_t Cc65RtRun(Cpu6502 *R, uint16_t Target, unsigned Id)
{
   const bool Arith = Id == Cc65Rt_Decsp4 || Id == Cc65Rt_Pusheax || Id == Cc65Rt_Addysp1 ||
                      Id == Cc65Rt_Addysp || Id == Cc65Rt_Tosaddeax || Id >= Cc65Rt_Tosandeax;
   if (Arith && (R->P & CPU6502_D)) return 0;
   if (Id >= Cc65Rt_Count) return 0;
   uint32_t Cy;
   switch (Id)
   {
      case Cc65Rt_Decsp4: Cy = Cc65RtDecsp4(R, Target); break;
      case Cc65Rt_Pusheax: Cy = Cc65RtPusheax(R, Target); break;
      case Cc65Rt_Ldeaxysp: Cy = Cc65RtLdeaxysp(R); break;
      case Cc65Rt_Ldeaxi: Cy = Cc65RtLdeaxi(R); break;
      case Cc65Rt_Steaxysp: Cy = Cc65RtSteaxysp(R); break;
      case Cc65Rt_Addysp1: Cy = Cc65RtAddysp1(R, Target); break;
      case Cc65Rt_Addysp: Cy = Cc65RtAddysp(R, Target); break;
      case Cc65Rt_Tosaddeax: case Cc65Rt_Tosandeax: case Cc65Rt_Tosoreax: case Cc65Rt_Tosxoreax:
         Cy = Cc65RtTosOp(R, Id);
         break;
      default: Cy = 0; break;
   }
   Cc65Rt.Calls[Id]++;
   if (!Cy) Cc65Rt.Declined[Id]++;
   return Cy;
}

#endif
