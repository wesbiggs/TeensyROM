// SPDX-License-Identifier: MIT
//
// cc65's runtime routines for 32-bit longs, answered in C for the 6502 in BasicEmu.h, through
// Cpu6502.h's hooks (CPU6502_HOOKS); BasicEmu.h includes this with BASIC_EMU_CC65 defined. Each
// port does what the routine does, byte for byte, the stack page's leftovers included, and
// returns the cycles the routine takes on a real 6502, so a speed paced by counted cycles holds
// for cc65 programs too.
//
// A program links the runtime wherever it lands, and its zero page (sp, sreg, ptr1, tmp1) moves
// between cc65 versions. So nothing is set up per program: as the run cache decodes a JSR or JMP,
// Cc65RtAt reads the bytes at its target, and a routine it knows by them, with the zero page its
// bytes name, becomes a hook. Its bytes are marked as decoded code, so a program loaded over it
// flushes the run cache and the list of hooks with it; and a hook whose page the banking has
// changed since runs the bytes there instead.
//
// A port declines (returns 0, nothing changed) where the routine would do something it does not
// cover: decimal mode for the routines with ADC or SBC, or a long on the stack, or at A/X for
// ldeaxi, that is in I/O or in the zero page or stack page.
//
// BasicEmu.h includes this twice: first for the types, which its state holds, then, with
// BASIC_EMU_STATE_READY defined, for the code.

#ifndef CC65_RT_TYPES_H
#define CC65_RT_TYPES_H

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

// One routine found in the 6502's memory: where, which, the zero page its bytes name, the routine
// it calls or jumps to (pusheax's decsp4, tosaddeax's addysp1), and the pages it was read from
typedef struct {
   uint16_t At, Sub;
   uint8_t Id, Sp, Sreg, Ptr1, Tmp1;
   const uint8_t *Page[2], *SubPage[2];
} Cc65RtHook;

#define CC65_RT_HOOKS 16   // the run cache's flushes start the list over

typedef struct {
   bool On;
   uint8_t Used;
   uint32_t Flushes;  // the run cache's Flushes the list belongs to
   Cc65RtHook Hook[CC65_RT_HOOKS];
   uint32_t Calls[Cc65Rt_Count], Declined[Cc65Rt_Count];
   uint64_t Ticks;    // BASIC_EMU_HOOK_CLOCK's ticks in the hooks, the call from the run loop included
} Cc65RtState;

#endif

#if defined(BASIC_EMU_STATE_READY) && !defined(CC65_RT_H)
#define CC65_RT_H

// The ports, and finding the routines, which runs only as the run cache decodes: either may sit
// in flash, the finding and its tables with no loss
#ifndef CC65_RT_FN
#define CC65_RT_FN BASIC_EMU_FN
#endif
#ifndef CC65_RT_FIND_FN
#define CC65_RT_FIND_FN BASIC_EMU_FN
#endif
#ifndef CC65_RT_CONST
#define CC65_RT_CONST BASIC_EMU_CONST
#endif

#define Cc65Rt (BasicEmu.Cc65)

CPU6502_INLINE uint8_t Cc65RtNz(uint8_t P, uint8_t V)
{
   return (uint8_t)((P & ~(CPU6502_N | CPU6502_Z)) | (V & CPU6502_N) | (V ? 0 : CPU6502_Z));
}

// The zero page and the stack page are always RAM, and the run cache watches neither for code:
// a store there is the byte and its dirty bit. Cc65RtAt takes only fields from $02 up whose pair
// stays in the page, so none reaches the port at $00/$01.
CPU6502_INLINE void Cc65RtDirty(uint16_t A) { BasicEmu.Dirty[A >> 3] |= (uint8_t)(1 << (A & 7)); }
CPU6502_INLINE uint8_t Cc65RtZr(uint8_t Z) { return BasicEmu.Ram[Z]; }
CPU6502_INLINE void Cc65RtZw(uint8_t Z, uint8_t V)
{
   BasicEmu.Ram[Z] = V;
   Cc65RtDirty(Z);
}
CPU6502_INLINE void Cc65RtPush(Cpu6502 *R, uint8_t V)
{
   const uint16_t A = (uint16_t)(0x100 | R->S--);
   BasicEmu.Ram[A] = V;
   Cc65RtDirty(A);
}
CPU6502_INLINE uint8_t Cc65RtPull(Cpu6502 *R) { return BasicEmu.Ram[0x100 | ++R->S]; }

CPU6502_INLINE uint32_t Cc65RtRts(Cpu6502 *R)
{
   const uint8_t Lo = Cc65RtPull(R);
   R->PC = (uint16_t)((Lo | Cc65RtPull(R) << 8) + 1);
   return 6;
}

CPU6502_INLINE uint16_t Cc65RtSp(const Cc65RtHook *H) { return (uint16_t)(Cc65RtZr(H->Sp) | Cc65RtZr((uint8_t)(H->Sp + 1)) << 8); }

// A taken branch's extra cycle where it lands on another page than the instruction after it
CPU6502_INLINE uint32_t Cc65RtCross(uint16_t Next, uint16_t Target) { return ((Next ^ Target) & 0xff00) ? 1 : 0; }

// (zp),Y's read from Base with Y = First..First+3: a cycle more for each across a page
CPU6502_INLINE uint32_t Cc65RtIy4(uint16_t Base, uint8_t First)
{
   if (First <= 0xfc)  // Y does not wrap: the last Y - (255 - Base's low byte) of them cross
   {
      const int Over = (int)(Base & 0xff) + First + 3 - 255;
      return Over <= 0 ? 0 : Over >= 4 ? 4 : (uint32_t)Over;
   }
   uint32_t Cy = 0;
   for (unsigned i = 0; i < 4; i++) Cy += (Base & 0xff) + (uint8_t)(First + i) > 0xff;
   return Cy;
}

// The four bytes a long at (Base),Y for Y = First..First+3 sits in, the index wrapping as the
// register does: a port takes them only if none is in the zero page, the stack page or I/O
CPU6502_INLINE bool Cc65RtLongOk(uint16_t Base, uint8_t First)
{
   const uint32_t A = (uint32_t)Base + First;
   if (First <= 0xfc && A >= 0x200 && A <= 0xfffc)  // four in a row, on at most two pages
      return BasicEmu.ReadMap[A >> 8] && BasicEmu.ReadMap[(A + 3) >> 8];
   for (unsigned i = 0; i < 4; i++)
   {
      const uint16_t A = (uint16_t)(Base + (uint8_t)(First + i));
      if (A < 0x200 || !BasicEmu.ReadMap[A >> 8]) return false;
   }
   return true;
}

// The four bytes in a row, on one page the 6502 reads as RAM, and with no decoded code among
// them: a long a port may read and write in place. NULL for the byte-by-byte way.
CPU6502_INLINE uint8_t *Cc65RtFast(uint16_t Base, uint8_t First)
{
   const uint16_t A = (uint16_t)(Base + First);
   if (First > 0xfc || (A & 0xff) > 0xfc) return NULL;
   const unsigned Pg = A >> 8;
   if (BasicEmu.ReadMap[Pg] != &BasicEmu.Ram[Pg << 8]) return NULL;
   const uint8_t *Code = &Cpu6502CacheOf()->Code[A >> 3];
   unsigned Bits = Code[0];
   if ((A & 7) > 4) Bits |= (unsigned)Code[1] << 8;  // A is $FFFC at most, so Code[1] is there
   if (Bits >> (A & 7) & 15) return NULL;
   return &BasicEmu.Ram[A];
}

// The dirty bits of a long Cc65RtFast gave
CPU6502_INLINE void Cc65RtDirty4(uint16_t A)
{
   uint8_t *D = &BasicEmu.Dirty[A >> 3];
   const unsigned Bits = 15u << (A & 7);
   D[0] |= (uint8_t)Bits;
   if (Bits > 0xff) D[1] |= (uint8_t)(Bits >> 8);
}

// Reads the long at (Base),Y, Y = First..First+3, into V[0..3]
CPU6502_INLINE void Cc65RtGet4(uint16_t Base, uint8_t First, uint8_t V[4])
{
   const uint8_t *F = Cc65RtFast(Base, First);
   if (F) memcpy(V, F, 4);
   else
      for (unsigned i = 0; i < 4; i++) V[i] = Cpu6502Read((uint16_t)(Base + (uint8_t)(First + i)));
}

// Writes V[0..3] there
CPU6502_INLINE void Cc65RtPut4(uint16_t Base, uint8_t First, const uint8_t V[4])
{
   uint8_t *F = Cc65RtFast(Base, First);
   if (F)
   {
      memcpy(F, V, 4);
      Cc65RtDirty4((uint16_t)(Base + First));
   }
   else
      for (unsigned i = 0; i < 4; i++) Cpu6502Write((uint16_t)(Base + (uint8_t)(First + i)), V[i]);
}

// decsp4 at E: LDA sp / SEC / SBC #4 / STA sp / BCC E+10 / RTS / E+10: DEC sp+1 / RTS
CPU6502_INLINE uint32_t Cc65RtDecsp4(Cpu6502 *R, const Cc65RtHook *H, uint16_t E)
{
   const uint8_t Lo = Cc65RtZr(H->Sp), Res = (uint8_t)(Lo - 4);
   Cc65RtZw(H->Sp, Res);
   R->A = Res;
   uint8_t P = (uint8_t)(R->P & ~(CPU6502_C | CPU6502_V));
   if ((Lo ^ 4) & (Lo ^ Res) & 0x80) P |= CPU6502_V;
   if (Lo >= 4)
   {
      R->P = Cc65RtNz((uint8_t)(P | CPU6502_C), Res);
      return 3 + 2 + 2 + 3 + 2 + Cc65RtRts(R);
   }
   const uint8_t Hi = (uint8_t)(Cc65RtZr((uint8_t)(H->Sp + 1)) - 1);
   Cc65RtZw((uint8_t)(H->Sp + 1), Hi);
   R->P = Cc65RtNz(P, Hi);
   return 3 + 2 + 2 + 3 + 3 + Cc65RtCross((uint16_t)(E + 9), (uint16_t)(E + 10)) + 5 + Cc65RtRts(R);
}

// pusheax at E: PHA / JSR decsp4 / LDY #3 / LDA sreg+1 / STA (sp),Y / DEY / LDA sreg /
// STA (sp),Y / DEY / TXA / STA (sp),Y / PLA / DEY / STA (sp),Y / RTS
static CC65_RT_FN uint32_t Cc65RtPusheax(Cpu6502 *R, const Cc65RtHook *H, uint16_t E)
{
   const uint16_t To = (uint16_t)(Cc65RtSp(H) - 4);
   if (!Cc65RtLongOk(To, 0)) return 0;
   Cc65RtPush(R, R->A);
   Cc65RtPush(R, (uint8_t)((E + 3) >> 8));
   Cc65RtPush(R, (uint8_t)(E + 3));
   const uint32_t Cy = 3 + 6 + Cc65RtDecsp4(R, H, H->Sub);
   R->A = Cc65RtPull(R);
   const uint8_t V[4] = { R->A, R->X, Cc65RtZr(H->Sreg), Cc65RtZr((uint8_t)(H->Sreg + 1)) };
   Cc65RtPut4(To, 0, V);
   R->Y = 0;
   R->P = Cc65RtNz(R->P, 0);
   return Cy + 2 + 3 + 6 + 2 + 3 + 6 + 2 + 2 + 6 + 4 + 2 + 6 + Cc65RtRts(R);
}

// ldeaxysp: LDA (sp),Y / STA sreg+1 / DEY / LDA (sp),Y / STA sreg / DEY / LDA (sp),Y / TAX /
// DEY / LDA (sp),Y / RTS
static CC65_RT_FN uint32_t Cc65RtLdeaxysp(Cpu6502 *R, const Cc65RtHook *H)
{
   const uint16_t Sp = Cc65RtSp(H);
   const uint8_t First = (uint8_t)(R->Y - 3);
   if (!Cc65RtLongOk(Sp, First)) return 0;
   uint8_t V[4];
   Cc65RtGet4(Sp, First, V);
   Cc65RtZw((uint8_t)(H->Sreg + 1), V[3]);
   Cc65RtZw(H->Sreg, V[2]);
   R->X = V[1];
   R->A = V[0];
   R->Y = First;
   R->P = Cc65RtNz(R->P, R->A);
   return 4 * 5 + 3 + 3 + 3 * 2 + 2 + Cc65RtIy4(Sp, First) + Cc65RtRts(R);
}

// ldeaxi: LDY #3 / STA ptr1 / STX ptr1+1 / LDA (ptr1),Y / DEY / STA sreg+1 / LDA (ptr1),Y /
// DEY / STA sreg / LDA (ptr1),Y / DEY / TAX / LDA (ptr1),Y / RTS
static CC65_RT_FN uint32_t Cc65RtLdeaxi(Cpu6502 *R, const Cc65RtHook *H)
{
   const uint16_t At = (uint16_t)(R->A | R->X << 8);
   if (!Cc65RtLongOk(At, 0)) return 0;
   Cc65RtZw(H->Ptr1, R->A);
   Cc65RtZw((uint8_t)(H->Ptr1 + 1), R->X);
   uint8_t V[4];
   Cc65RtGet4(At, 0, V);
   Cc65RtZw((uint8_t)(H->Sreg + 1), V[3]);
   Cc65RtZw(H->Sreg, V[2]);
   R->X = V[1];
   R->A = V[0];
   R->Y = 0;
   R->P = Cc65RtNz(R->P, R->A);
   return 2 + 3 + 3 + 4 * 5 + 3 * 2 + 3 + 3 + 2 + Cc65RtIy4(At, 0) + Cc65RtRts(R);
}

// steaxysp: STA (sp),Y / INY / PHA / TXA / STA (sp),Y / INY / LDA sreg / STA (sp),Y / INY /
// LDA sreg+1 / STA (sp),Y / PLA / RTS
static CC65_RT_FN uint32_t Cc65RtSteaxysp(Cpu6502 *R, const Cc65RtHook *H)
{
   const uint16_t Sp = Cc65RtSp(H);
   const uint8_t First = R->Y;
   if (!Cc65RtLongOk(Sp, First)) return 0;
   const uint8_t V[4] = { R->A, R->X, Cc65RtZr(H->Sreg), Cc65RtZr((uint8_t)(H->Sreg + 1)) };
   Cc65RtPush(R, R->A);
   Cc65RtPut4(Sp, First, V);
   R->A = Cc65RtPull(R);
   R->Y = (uint8_t)(First + 3);
   R->P = Cc65RtNz(R->P, R->A);
   return 6 + 2 + 3 + 2 + 6 + 2 + 3 + 6 + 2 + 3 + 6 + 4 + Cc65RtRts(R);
}

// addysp at E: PHA / CLC / TYA / ADC sp / STA sp / BCC E+11 / INC sp+1 / E+11: PLA / RTS
CPU6502_INLINE uint32_t Cc65RtAddysp(Cpu6502 *R, const Cc65RtHook *H, uint16_t E)
{
   Cc65RtPush(R, R->A);
   const uint8_t Lo = Cc65RtZr(H->Sp);
   const unsigned Sum = (unsigned)R->Y + Lo;
   const uint8_t Res = (uint8_t)Sum;
   Cc65RtZw(H->Sp, Res);
   uint8_t P = (uint8_t)(R->P & ~(CPU6502_C | CPU6502_V));
   if (~(R->Y ^ Lo) & (R->Y ^ Res) & 0x80) P |= CPU6502_V;
   uint32_t Cy = 3 + 2 + 2 + 3 + 3;
   if (Sum > 0xff)
   {
      P |= CPU6502_C;
      Cc65RtZw((uint8_t)(H->Sp + 1), (uint8_t)(Cc65RtZr((uint8_t)(H->Sp + 1)) + 1));
      Cy += 2 + 5;
   }
   else Cy += 3 + Cc65RtCross((uint16_t)(E + 9), (uint16_t)(E + 11));
   R->A = Cc65RtPull(R);
   R->P = Cc65RtNz(P, R->A);
   return Cy + 4 + Cc65RtRts(R);
}

// addysp1: INY, then addysp
CPU6502_INLINE uint32_t Cc65RtAddysp1(Cpu6502 *R, const Cc65RtHook *H, uint16_t E)
{
   R->Y++;
   return 2 + Cc65RtAddysp(R, H, (uint16_t)(E + 1));
}

// tosaddeax ([CLC] for ADC): LDY #0 / op (sp),Y / INY / STA tmp1 / TXA / op (sp),Y / TAX /
// INY / LDA sreg / op (sp),Y / STA sreg / INY / LDA sreg+1 / op (sp),Y / STA sreg+1 /
// LDA tmp1 / JMP addysp1
static CC65_RT_FN uint32_t Cc65RtTosOp(Cpu6502 *R, const Cc65RtHook *H)
{
   const uint16_t Sp = Cc65RtSp(H);
   if (!Cc65RtLongOk(Sp, 0)) return 0;
   uint8_t B[4], V[4] = { R->A, R->X, Cc65RtZr(H->Sreg), Cc65RtZr((uint8_t)(H->Sreg + 1)) };
   Cc65RtGet4(Sp, 0, B);
   uint32_t Cy = 2 + 4 * 5 + 3 * 2 + 3 + 2 + 2 + 3 + 3 + 3 + 3 + 3 + 3 + Cc65RtIy4(Sp, 0);
   switch (H->Id)
   {
      case Cc65Rt_Tosaddeax:
      {
         uint32_t L = (uint32_t)V[0] | (uint32_t)V[1] << 8 | (uint32_t)V[2] << 16 | (uint32_t)V[3] << 24;
         L += (uint32_t)B[0] | (uint32_t)B[1] << 8 | (uint32_t)B[2] << 16 | (uint32_t)B[3] << 24;
         V[0] = (uint8_t)L;
         V[1] = (uint8_t)(L >> 8);
         V[2] = (uint8_t)(L >> 16);
         V[3] = (uint8_t)(L >> 24);
         Cy += 2;
         break;
      }
      case Cc65Rt_Tosandeax: for (int i = 0; i < 4; i++) V[i] &= B[i]; break;
      case Cc65Rt_Tosoreax: for (int i = 0; i < 4; i++) V[i] |= B[i]; break;
      default: for (int i = 0; i < 4; i++) V[i] ^= B[i]; break;
   }
   Cc65RtZw(H->Tmp1, V[0]);
   R->X = V[1];
   Cc65RtZw(H->Sreg, V[2]);
   Cc65RtZw((uint8_t)(H->Sreg + 1), V[3]);
   R->A = V[0];
   R->Y = 3;
   return Cy + Cc65RtAddysp1(R, H, H->Sub);
}

// ---- finding the routines ----
//
// Each routine by its bytes, as cc65's C64 runtime assembles it: a literal byte, or one of the
// zero page or address fields below, which must agree wherever they appear.
enum { CC65_F_SP = 0x100, CC65_F_SP1, CC65_F_SREG, CC65_F_SREG1, CC65_F_PTR1, CC65_F_PTR11, CC65_F_TMP1,
       CC65_F_SUBLO, CC65_F_SUBHI, CC65_F_END = 0xffff };
#define S_ CC65_F_SP
#define S1 CC65_F_SP1
#define R_ CC65_F_SREG
#define R1 CC65_F_SREG1
#define P_ CC65_F_PTR1
#define P1 CC65_F_PTR11
#define T_ CC65_F_TMP1
#define JL CC65_F_SUBLO
#define JH CC65_F_SUBHI
#define E_ CC65_F_END
static const uint16_t Cc65RtDecsp4Sig[] CC65_RT_CONST = { 0xa5, S_, 0x38, 0xe9, 0x04, 0x85, S_, 0x90, 0x01, 0x60, 0xc6, S1, 0x60, E_ };
static const uint16_t Cc65RtPusheaxSig[] CC65_RT_CONST = { 0x48, 0x20, JL, JH, 0xa0, 0x03, 0xa5, R1, 0x91, S_, 0x88, 0xa5, R_, 0x91, S_,
   0x88, 0x8a, 0x91, S_, 0x68, 0x88, 0x91, S_, 0x60, E_ };
static const uint16_t Cc65RtLdeaxyspSig[] CC65_RT_CONST = { 0xb1, S_, 0x85, R1, 0x88, 0xb1, S_, 0x85, R_, 0x88, 0xb1, S_, 0xaa, 0x88,
   0xb1, S_, 0x60, E_ };
static const uint16_t Cc65RtLdeaxiSig[] CC65_RT_CONST = { 0xa0, 0x03, 0x85, P_, 0x86, P1, 0xb1, P_, 0x88, 0x85, R1, 0xb1, P_, 0x88,
   0x85, R_, 0xb1, P_, 0x88, 0xaa, 0xb1, P_, 0x60, E_ };
static const uint16_t Cc65RtSteaxyspSig[] CC65_RT_CONST = { 0x91, S_, 0xc8, 0x48, 0x8a, 0x91, S_, 0xc8, 0xa5, R_, 0x91, S_, 0xc8, 0xa5,
   R1, 0x91, S_, 0x68, 0x60, E_ };
static const uint16_t Cc65RtAddysp1Sig[] CC65_RT_CONST = { 0xc8, 0x48, 0x18, 0x98, 0x65, S_, 0x85, S_, 0x90, 0x02, 0xe6, S1, 0x68, 0x60, E_ };
static const uint16_t Cc65RtAddyspSig[] CC65_RT_CONST = { 0x48, 0x18, 0x98, 0x65, S_, 0x85, S_, 0x90, 0x02, 0xe6, S1, 0x68, 0x60, E_ };
// tosaddeax has a CLC before it; the others are the same with AND, ORA or EOR for ADC
static const uint16_t Cc65RtTosaddeaxSig[] CC65_RT_CONST = { 0x18, 0xa0, 0x00, 0x71, S_, 0xc8, 0x85, T_, 0x8a, 0x71, S_, 0xaa, 0xc8,
   0xa5, R_, 0x71, S_, 0x85, R_, 0xc8, 0xa5, R1, 0x71, S_, 0x85, R1, 0xa5, T_, 0x4c, JL, JH, E_ };
static const uint16_t Cc65RtTosandeaxSig[] CC65_RT_CONST = { 0xa0, 0x00, 0x31, S_, 0xc8, 0x85, T_, 0x8a, 0x31, S_, 0xaa, 0xc8,
   0xa5, R_, 0x31, S_, 0x85, R_, 0xc8, 0xa5, R1, 0x31, S_, 0x85, R1, 0xa5, T_, 0x4c, JL, JH, E_ };
static const uint16_t Cc65RtTosoreaxSig[] CC65_RT_CONST = { 0xa0, 0x00, 0x11, S_, 0xc8, 0x85, T_, 0x8a, 0x11, S_, 0xaa, 0xc8,
   0xa5, R_, 0x11, S_, 0x85, R_, 0xc8, 0xa5, R1, 0x11, S_, 0x85, R1, 0xa5, T_, 0x4c, JL, JH, E_ };
static const uint16_t Cc65RtTosxoreaxSig[] CC65_RT_CONST = { 0xa0, 0x00, 0x51, S_, 0xc8, 0x85, T_, 0x8a, 0x51, S_, 0xaa, 0xc8,
   0xa5, R_, 0x51, S_, 0x85, R_, 0xc8, 0xa5, R1, 0x51, S_, 0x85, R1, 0xa5, T_, 0x4c, JL, JH, E_ };
#undef S_
#undef S1
#undef R_
#undef R1
#undef P_
#undef P1
#undef T_
#undef JL
#undef JH
#undef E_

static const uint16_t *const Cc65RtSig[Cc65Rt_Count] CC65_RT_CONST = {
   NULL, Cc65RtDecsp4Sig, Cc65RtPusheaxSig, Cc65RtLdeaxyspSig, Cc65RtLdeaxiSig, Cc65RtSteaxyspSig,
   Cc65RtAddysp1Sig, Cc65RtAddyspSig, Cc65RtTosaddeaxSig, Cc65RtTosandeaxSig, Cc65RtTosoreaxSig, Cc65RtTosxoreaxSig,
};

// The routine each one calls or jumps to, Cc65Rt_None for none
static const uint8_t Cc65RtSubOf[Cc65Rt_Count] CC65_RT_CONST = {
   Cc65Rt_None, Cc65Rt_None, Cc65Rt_Decsp4, Cc65Rt_None, Cc65Rt_None, Cc65Rt_None,
   Cc65Rt_None, Cc65Rt_None, Cc65Rt_Addysp1, Cc65Rt_Addysp1, Cc65Rt_Addysp1, Cc65Rt_Addysp1,
};

// The fields a match found; 0x100 and up for one not seen
typedef struct { uint16_t V[9]; } Cc65RtFields;

static CC65_RT_FIND_FN unsigned Cc65RtSigLen(const uint16_t *Sig)
{
   unsigned n = 0;
   while (Sig[n] != CC65_F_END) n++;
   return n;
}

// Whether the bytes at At, as the run cache would read them as code, are routine Id: its fields
// into F, agreeing with what F holds already, and the two pages it read from into Page
static CC65_RT_FIND_FN bool Cc65RtMatch(uint16_t At, unsigned Id, Cc65RtFields *F, const uint8_t *Page[2])
{
   const uint16_t *Sig = Cc65RtSig[Id];
   const unsigned Pg = At >> 8;
   if (Pg < 2 || Pg == 0xff) return false;
   Page[0] = Cpu6502Page(Pg);
   Page[1] = Cpu6502Page(Pg + 1);
   if (!Page[0]) return false;
   for (unsigned i = 0; Sig[i] != CC65_F_END; i++)
   {
      const unsigned Off = (At & 0xff) + i;
      if (Off > 0xff && !Page[1]) return false;
      const uint8_t B = Off > 0xff ? Page[1][Off - 0x100] : Page[0][Off];
      const uint16_t W = Sig[i];
      if (W < 0x100)
      {
         if (B != W) return false;
         continue;
      }
      uint16_t *V = &F->V[W - CC65_F_SP];
      if (*V >= 0x100) *V = B;
      else if (*V != B) return false;
   }
   // a pair's second byte is the next zero-page address
   const uint16_t *V = F->V;
   for (unsigned k = 0; k < 6; k += 2)
      if (V[k] < 0x100 && V[k + 1] < 0x100 && V[k + 1] != (uint8_t)(V[k] + 1)) return false;
   return true;
}

// The zero page the fields name, each from $02 up with its pair in the page, and none on another
static CC65_RT_FIND_FN bool Cc65RtZpOk(const Cc65RtFields *F)
{
   uint8_t Seen[4];
   unsigned N = 0;
   for (unsigned k = 0; k < 7; k += 2)
   {
      if (F->V[k] >= 0x100) continue;
      const unsigned Z = F->V[k], Len = k == 6 ? 1 : 2;  // tmp1 is a byte
      if (Z < 2 || Z + Len > 0x100) return false;
      for (unsigned j = 0; j < N; j++)
         if (Z < Seen[j] + 2u && Seen[j] < Z + Len) return false;
      Seen[N++] = (uint8_t)Z;
   }
   return true;
}

// Marks Len bytes at At as code the run cache holds, so a write there flushes it, and with it
// every hook found
static CC65_RT_FIND_FN void Cc65RtMark(uint16_t At, unsigned Len)
{
   Cpu6502Cache *C = Cpu6502CacheOf();
   for (unsigned i = 0; i < Len; i++)
   {
      const uint16_t A = (uint16_t)(At + i);
      if (Cpu6502PageIsRam(A >> 8)) C->Code[A >> 3] |= (uint8_t)(1 << (A & 7));
   }
}

// Cpu6502HookAt's answer: 1 + the hook's index if Target is one of the routines, else 0
static CC65_RT_FIND_FN unsigned Cc65RtAt(uint16_t Target)
{
   if (!Cc65Rt.On) return 0;
   Cpu6502Cache *C = Cpu6502CacheOf();
   if (Cc65Rt.Flushes != C->Flushes)
   {
      Cc65Rt.Flushes = C->Flushes;
      Cc65Rt.Used = 0;
   }
   for (unsigned i = 0; i < Cc65Rt.Used; i++)
      if (Cc65Rt.Hook[i].At == Target) return i + 1;
   if (Cc65Rt.Used >= CC65_RT_HOOKS) return 0;
   const uint8_t *First = Cpu6502Page(Target >> 8);
   if (!First) return 0;
   const uint8_t Op = First[Target & 0xff];
   for (unsigned Id = Cc65Rt_Decsp4; Id < Cc65Rt_Count; Id++)
   {
      if (Cc65RtSig[Id][0] != Op) continue;  // every routine starts with a literal byte
      Cc65RtHook H;
      Cc65RtFields F;
      for (unsigned k = 0; k < 9; k++) F.V[k] = 0x100;
      if (!Cc65RtMatch(Target, Id, &F, H.Page)) continue;
      H.At = Target;
      H.Id = (uint8_t)Id;
      H.Sub = 0;
      H.SubPage[0] = H.SubPage[1] = NULL;
      const unsigned Sub = Cc65RtSubOf[Id];
      if (Sub != Cc65Rt_None)
      {
         H.Sub = (uint16_t)(F.V[CC65_F_SUBLO - CC65_F_SP] | F.V[CC65_F_SUBHI - CC65_F_SP] << 8);
         if (!Cc65RtMatch(H.Sub, Sub, &F, H.SubPage)) continue;
         Cc65RtMark(H.Sub, Cc65RtSigLen(Cc65RtSig[Sub]));
      }
      // ports that write the zero page they read must find the fields apart
      H.Sp = (uint8_t)F.V[0];
      H.Sreg = (uint8_t)F.V[2];
      H.Ptr1 = (uint8_t)F.V[4];
      H.Tmp1 = (uint8_t)F.V[6];
      if (!Cc65RtZpOk(&F)) continue;
      Cc65RtMark(Target, Cc65RtSigLen(Cc65RtSig[Id]));
      Cc65Rt.Hook[Cc65Rt.Used] = H;
      return ++Cc65Rt.Used;
   }
   return 0;
}

// Cpu6502HookRun's: hook Index - 1 at Target, from the JSR or JMP at Pc
static CC65_RT_FN uint32_t Cc65RtRun(Cpu6502 *R, uint16_t Target, unsigned Index, uint16_t Pc)
{
   if (!(Index & 0x80))
   {
      Cc65RtPush(R, (uint8_t)((Pc + 2) >> 8));
      Cc65RtPush(R, (uint8_t)(Pc + 2));
   }
   R->PC = Target;
   Index &= 0x7f;
   if (Index == 0 || Index > Cc65Rt.Used) return 0;
   const Cc65RtHook *H = &Cc65Rt.Hook[Index - 1];
   const unsigned Id = H->Id;
   // the banking may show other bytes there now than when it was found
   const unsigned Pg = Target >> 8;
   if (H->At != Target || Cpu6502Page(Pg) != H->Page[0] || Cpu6502Page((Pg + 1) & 0xff) != H->Page[1]) return 0;
   if (H->Sub)
   {
      const unsigned SubPg = H->Sub >> 8;
      if (Cpu6502Page(SubPg) != H->SubPage[0] || Cpu6502Page((SubPg + 1) & 0xff) != H->SubPage[1]) return 0;
   }
   Cc65Rt.Calls[Id]++;
   uint32_t Cy = 0;
   const bool Arith = Id != Cc65Rt_Ldeaxysp && Id != Cc65Rt_Ldeaxi && Id != Cc65Rt_Steaxysp;
   if (!Arith || !(R->P & CPU6502_D))
      switch (Id)
      {
         case Cc65Rt_Decsp4: Cy = Cc65RtDecsp4(R, H, Target); break;
         case Cc65Rt_Pusheax: Cy = Cc65RtPusheax(R, H, Target); break;
         case Cc65Rt_Ldeaxysp: Cy = Cc65RtLdeaxysp(R, H); break;
         case Cc65Rt_Ldeaxi: Cy = Cc65RtLdeaxi(R, H); break;
         case Cc65Rt_Steaxysp: Cy = Cc65RtSteaxysp(R, H); break;
         case Cc65Rt_Addysp1: Cy = Cc65RtAddysp1(R, H, Target); break;
         case Cc65Rt_Addysp: Cy = Cc65RtAddysp(R, H, Target); break;
         default: Cy = Cc65RtTosOp(R, H); break;
      }
   if (!Cy) Cc65Rt.Declined[Id]++;
   return Cy;
}

// For BasicEmuInit: on, with no routine found yet
static CC65_RT_FIND_FN void Cc65RtReset(void)
{
   memset(&Cc65Rt, 0, sizeof Cc65Rt);
   Cc65Rt.On = true;
   Cc65Rt.Flushes = Cpu6502CacheOf()->Flushes;
}

CPU6502_INLINE unsigned Cpu6502HookAt(uint16_t Target) { return Cc65RtAt(Target); }
// Out of line: inlined, the ports would land in the run loop, in ITCM, whatever CC65_RT_FN says
static CC65_RT_FN __attribute__((noinline)) uint32_t Cpu6502HookRun(Cpu6502 *R, uint16_t Target, unsigned Id, uint16_t Pc)
{
   const uint32_t Began = BASIC_EMU_HOOK_CLOCK();
   const uint32_t Cy = Cc65RtRun(R, Target, Id, Pc);
   Cc65Rt.Ticks += (uint32_t)(BASIC_EMU_HOOK_CLOCK() - Began);
   return Cy;
}

#endif
