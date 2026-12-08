// SPDX-License-Identifier: MIT
//
// A C64 run on the Teensy rather than by its own CPU: the BASIC and KERNAL ROMs run in
// Cpu6502.h against a copy of the C64's RAM, and only what the C64's chips must see crosses the
// bus. While it runs, the real 6510 is held, as the REU holds it.
//
//   - RAM is the copy here. Writes mark a dirty bitmap; BasicEmuFlushVideo writes the dirty bytes
//     the VIC can see (screen, character set or bitmap, sprites) to the C64, about once a frame.
//   - I/O ($D000-$DFFF while the 6510's port maps it in) goes to the bus, one access for each the
//     6502 makes, through two functions the includer defines (DMA on the board):
//
//       static inline uint8_t BasicEmuBusRead(uint16_t Addr);
//       static inline void BasicEmuBusWrite(uint16_t Addr, uint8_t Value);
//
//     The includer also defines Cpu6502IrqLine and Cpu6502TakeNmi (see Cpu6502.h): with the
//     6510 held, nothing else answers the CIAs' and VIC's interrupts.
//   - After BasicEmuSetLazy, a RAM page is read from the C64 on its first read, through a third:
//
//       static inline bool BasicEmuBusFetch(uint8_t Page, uint8_t Out[256]);
//
//     DMA sees what the held 6510's port maps, so RAM under a ROM fetches as the ROM, and RAM
//     at $D000-$DFFF is never fetched: it keeps what the copy holds.
//   - The 6510's own port, $00/$01, is inside the CPU, where DMA cannot reach it, so it is
//     modeled here and decides the banking.
//   - BasicEmuInit patches a JAM over the first byte of each float routine CbmFloat.h ports, in
//     the copy of the ROM. Reaching one calls the C port with the registers it could not see
//     from the cartridge, and returns from the routine; if the port declines (the ROM raises an
//     error itself), the patched instruction runs and the ROM carries on.
//   - The same way, BASIC's hottest loops outside the float routines are answered in C, leaving
//     the 6502 as the ROM's loop would, cycle count included: PTRGET's search of the variables,
//     the search of the arrays and the index multiply, and CHRGET, at each JSR or JMP to it from
//     the BASIC ROM. CHRGET is answered only while $0073-$008A hold the KERNAL's copy of it.
//     A program that PEEKs one of the patched ROM bytes reads the JAM.
//
// No cartridge is mapped (GAME and EXROM high). Nothing here keeps the C64's timing.
#ifndef BASIC_EMU_H
#define BASIC_EMU_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "CbmFloat.h"
#include "Cpu6502.h"

// Where the code and the tables go: FLASHMEM and PROGMEM on the board. The 92 KB of state is a
// static, or with BASIC_EMU_ON_HEAP defined, wherever the includer points BasicEmuHeap.
#ifndef BASIC_EMU_FN
#define BASIC_EMU_FN
#endif
#ifndef BASIC_EMU_CONST
#define BASIC_EMU_CONST
#endif
// A free-running cycle counter, if the includer wants the time in the hooks (HookTicks)
#ifndef BASIC_EMU_HOOK_CLOCK
#define BASIC_EMU_HOOK_CLOCK() 0u
#endif

CPU6502_INLINE uint8_t BasicEmuBusRead(uint16_t Addr);
CPU6502_INLINE void BasicEmuBusWrite(uint16_t Addr, uint8_t Value);
CPU6502_INLINE bool BasicEmuBusFetch(uint8_t Page, uint8_t Out[256]);

typedef enum {
   BasicEmuHook_FAddT, BasicEmuHook_FSubT, BasicEmuHook_FMultT, BasicEmuHook_FDivT,
   BasicEmuHook_FAdd, BasicEmuHook_FSub, BasicEmuHook_FMult, BasicEmuHook_FDiv,
   BasicEmuHook_Fin, BasicEmuHook_Qint, BasicEmuHook_Ayint,
   BasicEmuHook_VarSearch, BasicEmuHook_AryScan, BasicEmuHook_Umult, BasicEmuHook_Chrget,
   BasicEmuHook_Count
} BasicEmuHookId;

// the entries tools/basic-accel/float-cases.mjs ROUTINES names, then the loops; CHRGET's are
// BasicEmuChrgetSites
static const uint16_t BasicEmuHookAddr[BasicEmuHook_Count] BASIC_EMU_CONST = {
   0xb86a, 0xb853, 0xba2b, 0xbb12, 0xb867, 0xb850, 0xba28, 0xbb0f, 0xbcf3, 0xbc9b, 0xb1bf,
   0xb0e7, 0xb218, 0xb355, 0,
};

// Every JSR $0073, JSR $0079, JMP $0073 and JMP $0079 in the BASIC ROM; the JMPs last
#define BASIC_EMU_CHRGET_JMPS 4
static const uint16_t BasicEmuChrgetSites[] BASIC_EMU_CONST = {
   0xa48a, 0xa6b3, 0xa799, 0xa7e4, 0xa812, 0xa95f, 0xa99f, 0xab13, 0xab82, 0xac51, 0xad84, 0xadd1, 0xae8a, 0xafaa,
   0xb0a5, 0xb0b0, 0xb0d8, 0xb1b2, 0xb79b, 0xbd0a, 0xbd17, 0xbd30, 0xa6aa, 0xa792, 0xa897, 0xa92b, 0xa940, 0xaa9d,
   0xac2c, 0xac91, 0xacad, 0xacd4, 0xad7d, 0xadb8, 0xb085, 0xb08d, 0xb094, 0xb202, 0xb441, 0xb73b, 0xb7d7, 0xb834,
   0xa801, 0xaea5, 0xaf05, 0xb7aa,
};
#define BASIC_EMU_CHRGET_SITES (sizeof BasicEmuChrgetSites / sizeof BasicEmuChrgetSites[0])

// CHRGET as the KERNAL copies it to $0073, but for TXTPTR, its operand at $7A/$7B
static const uint8_t BasicEmuChrgetCode[24] BASIC_EMU_CONST = {
   0xe6, 0x7a, 0xd0, 0x02, 0xe6, 0x7b, 0xad, 0x00, 0x00, 0xc9, 0x3a, 0xb0,
   0x0a, 0xc9, 0x20, 0xf0, 0xef, 0x38, 0xe9, 0x30, 0x38, 0xe9, 0xd0, 0x60,
};

typedef struct {
   const uint8_t *ReadMap[256];  // each page as a read sees it, by the port; NULL where it is I/O
   uint8_t Ram[0x10000];         // $00 and $01 hold what the port reads, for ReadMap
   uint8_t Basic[0x2000], Kernal[0x2000], Chargen[0x1000];
   uint8_t Dirty[0x10000 / 8];
   uint8_t Loaded[256 / 8];  // RAM pages the copy holds; all of them unless BasicEmuSetLazy
   uint32_t Fetched, FetchFailed;  // pages, and of those, ones BasicEmuBusFetch could not read
   uint8_t IoLast[0x1000];  // the last value the 6502 wrote to each I/O address
   uint8_t Ddr, Port;       // the 6510's $00 and $01
   uint8_t Original[BasicEmuHook_Count];  // the ROM byte each JAM replaced
   uint32_t HookCalls[BasicEmuHook_Count], HookNative[BasicEmuHook_Count];
   uint64_t HookTicks;  // BASIC_EMU_HOOK_CLOCK's ticks in the hooks
   uint64_t HookTicksBy[BasicEmuHook_Count];
   CbmCpu Cbm;  // a hook's registers and zero page
   CbmFinMemo FinMemo;
} BasicEmuState;

#ifdef BASIC_EMU_ON_HEAP
static BasicEmuState *BasicEmuHeap;
#define BasicEmu (*BasicEmuHeap)
#else
static BasicEmuState BasicEmu;
#endif

// The port's lines as the PLA sees them: an input bit is pulled up
CPU6502_INLINE uint8_t BasicEmuLines(void) { return (uint8_t)((BasicEmu.Port & BasicEmu.Ddr) | ~BasicEmu.Ddr); }
CPU6502_INLINE bool BasicEmuIoVisible(uint8_t L) { return (L & 3) && (L & 4); }

CPU6502_INLINE void BasicEmuMarkDirty(uint16_t Addr) { BasicEmu.Dirty[Addr >> 3] |= (uint8_t)(1 << (Addr & 7)); }

CPU6502_INLINE bool BasicEmuLoaded(unsigned Page) { return BasicEmu.Loaded[Page >> 3] & (1 << (Page & 7)); }

// A page as the port's lines L map it for a read: RAM, a ROM, or NULL for I/O
static BASIC_EMU_FN const uint8_t *BasicEmuPageMap(unsigned Page, uint8_t L)
{
   if (Page >= 0xa0 && Page < 0xc0 && (L & 3) == 3) return &BasicEmu.Basic[(Page - 0xa0) << 8];
   if (Page >= 0xe0 && (L & 2)) return &BasicEmu.Kernal[(Page - 0xe0) << 8];
   if (Page >= 0xd0 && Page < 0xe0 && (L & 3)) return (L & 4) ? NULL : &BasicEmu.Chargen[(Page - 0xd0) << 8];
   return &BasicEmu.Ram[Page << 8];
}

// ReadMap and $00/$01 from the port, after a write to either. A RAM page not loaded yet maps to
// NULL, as I/O does, so its first read takes the slow path.
static BASIC_EMU_FN void BasicEmuRemap(void)
{
   uint8_t L = BasicEmuLines();
   for (unsigned Page = 0; Page < 256; Page++)
   {
      const uint8_t *At = BasicEmuPageMap(Page, L);
      if (At == &BasicEmu.Ram[Page << 8] && !BasicEmuLoaded(Page)) At = NULL;
      BasicEmu.ReadMap[Page] = At;
   }
   BasicEmu.Ram[0] = BasicEmu.Ddr;
   BasicEmu.Ram[1] = (uint8_t)((BasicEmu.Port & BasicEmu.Ddr) | (~BasicEmu.Ddr & 0x17));
}

// Loads Page from the C64 if it is RAM the copy does not hold yet; false if it is I/O. A byte
// written before the fetch keeps its value, and a page written all through is not fetched.
static BASIC_EMU_FN __attribute__((noinline)) bool BasicEmuFetch(unsigned Page)
{
   uint8_t *Ram = &BasicEmu.Ram[Page << 8];
   if (BasicEmuLoaded(Page) || BasicEmuPageMap(Page, BasicEmuLines()) != Ram) return false;
   const uint8_t *D = &BasicEmu.Dirty[Page << 5];
   bool AllDirty = true;
   for (int i = 0; i < 32; i++) AllDirty &= D[i] == 0xff;
   if (!AllDirty && (Page < 0xd0 || Page >= 0xe0))
   {
      uint8_t In[256];
      BasicEmu.Fetched++;
      if (!BasicEmuBusFetch((uint8_t)Page, In)) BasicEmu.FetchFailed++;
      else
         for (unsigned i = Page ? 0 : 2; i < 256; i++)  // $00/$01 are the port's
            if (!(D[i >> 3] & (1 << (i & 7)))) Ram[i] = In[i];
   }
   BasicEmu.Loaded[Page >> 3] |= (uint8_t)(1 << (Page & 7));
   BasicEmu.ReadMap[Page] = Ram;
   return true;
}

// A read without side effects, for the hooks' operands: false where it would reach I/O
CPU6502_INLINE bool BasicEmuPeek(uint16_t Addr, uint8_t *Value)
{
   const uint8_t *Page = BasicEmu.ReadMap[Addr >> 8];
   if (!Page && !BasicEmuFetch(Addr >> 8)) return false;
   *Value = BasicEmu.ReadMap[Addr >> 8][Addr & 0xff];
   return true;
}

static BASIC_EMU_FN __attribute__((noinline)) uint8_t BasicEmuReadSlow(uint16_t Addr)
{
   if (BasicEmuFetch(Addr >> 8)) return BasicEmu.ReadMap[Addr >> 8][Addr & 0xff];
   return BasicEmuBusRead(Addr);
}

CPU6502_INLINE uint8_t Cpu6502Read(uint16_t Addr)
{
   const uint8_t *Page = BasicEmu.ReadMap[Addr >> 8];
   if (Page) return Page[Addr & 0xff];
   return BasicEmuReadSlow(Addr);
}

// Writes to the port, and to $D000-$DFFF, which is I/O or RAM by the port
static BASIC_EMU_FN __attribute__((noinline)) void BasicEmuWriteSlow(uint16_t Addr, uint8_t Value)
{
   if (Addr < 2)
   {
      if (Addr) BasicEmu.Port = Value;
      else BasicEmu.Ddr = Value;
      BasicEmuRemap();
      return;
   }
   if (!BasicEmu.ReadMap[Addr >> 8])
   {
      BasicEmu.IoLast[Addr - 0xd000] = Value;
      BasicEmuBusWrite(Addr, Value);
      return;
   }
   BasicEmu.Ram[Addr] = Value;
   BasicEmuMarkDirty(Addr);
}

CPU6502_INLINE void Cpu6502Write(uint16_t Addr, uint8_t Value)
{
   if (Addr >= 2 && (uint16_t)(Addr - 0xd000) >= 0x1000)
   {
      BasicEmu.Ram[Addr] = Value;
      BasicEmuMarkDirty(Addr);
   }
   else BasicEmuWriteSlow(Addr, Value);
}

CPU6502_INLINE void Cpu6502Modify(uint16_t Addr, uint8_t Old, uint8_t New)
{
   if ((uint16_t)(Addr - 0xd000) < 0x1000 && !BasicEmu.ReadMap[Addr >> 8]) BasicEmuBusWrite(Addr, Old);
   Cpu6502Write(Addr, New);
}

// Ram, Basic, Kernal and Chargen as the C64 holds them, Ram and Chargen NULL for zeros; Hooks is
// a mask of 1 << BasicEmuHookId
static BASIC_EMU_FN __attribute__((unused)) void BasicEmuInit(const uint8_t Ram[0x10000], const uint8_t Basic[0x2000],
                                                             const uint8_t Kernal[0x2000], const uint8_t Chargen[0x1000],
                                                             uint32_t Hooks)
{
   if (Ram) memcpy(BasicEmu.Ram, Ram, sizeof BasicEmu.Ram);
   else memset(BasicEmu.Ram, 0, sizeof BasicEmu.Ram);
   memcpy(BasicEmu.Basic, Basic, sizeof BasicEmu.Basic);
   memcpy(BasicEmu.Kernal, Kernal, sizeof BasicEmu.Kernal);
   if (Chargen) memcpy(BasicEmu.Chargen, Chargen, sizeof BasicEmu.Chargen);
   else memset(BasicEmu.Chargen, 0, sizeof BasicEmu.Chargen);
   memset(BasicEmu.Dirty, 0, sizeof BasicEmu.Dirty);
   memset(BasicEmu.Loaded, 0xff, sizeof BasicEmu.Loaded);
   BasicEmu.Fetched = BasicEmu.FetchFailed = 0;
   memset(BasicEmu.IoLast, 0, sizeof BasicEmu.IoLast);
   memset(BasicEmu.HookCalls, 0, sizeof BasicEmu.HookCalls);
   memset(BasicEmu.HookNative, 0, sizeof BasicEmu.HookNative);
   BasicEmu.HookTicks = 0;
   memset(BasicEmu.HookTicksBy, 0, sizeof BasicEmu.HookTicksBy);
   memset(&BasicEmu.FinMemo, 0, sizeof BasicEmu.FinMemo);
   BasicEmu.Ddr = 0x2f;
   BasicEmu.Port = 0x37;
   BasicEmuRemap();
   for (int i = 0; i < BasicEmuHook_Count; i++)
   {
      if (!BasicEmuHookAddr[i]) continue;
      uint8_t *At = &BasicEmu.Basic[BasicEmuHookAddr[i] - 0xa000];
      BasicEmu.Original[i] = *At;
      if (Hooks & (1u << i)) *At = 0x02;  // JAM
   }
   if (Hooks & (1u << BasicEmuHook_Chrget))
      for (unsigned i = 0; i < BASIC_EMU_CHRGET_SITES; i++) BasicEmu.Basic[BasicEmuChrgetSites[i] - 0xa000] = 0x02;
}

// From here every RAM page is fetched from the C64 on its first read, rather than taken from the
// RAM BasicEmuInit was given
static BASIC_EMU_FN __attribute__((unused)) void BasicEmuSetLazy(void)
{
   memset(BasicEmu.Loaded, 0, sizeof BasicEmu.Loaded);
   BasicEmuRemap();
}

// The zero page, fetched first if this is its first read
CPU6502_INLINE const uint8_t *BasicEmuZp(void)
{
   if (!BasicEmu.ReadMap[0]) BasicEmuFetch(0);
   return BasicEmu.Ram;
}

// The hooks' registers and zero page in and out
static BASIC_EMU_FN void BasicEmuToCbm(const Cpu6502 *Cpu, CbmCpu *C)
{
   memcpy(C->Zp, BasicEmuZp(), 256);
   C->A = Cpu->A;
   C->X = Cpu->X;
   C->Y = Cpu->Y;
   C->P = Cpu->P;
   C->Set = 0;
}

static BASIC_EMU_FN void BasicEmuFromCbm(Cpu6502 *Cpu, const CbmCpu *C)
{
   // a word at a time: byte by byte, the compare took most of a float hook's time on the TR+
   for (int w = 0; w < 256; w += 4)
   {
      uint32_t Was, Now;
      memcpy(&Was, &BasicEmu.Ram[w], 4);
      memcpy(&Now, &C->Zp[w], 4);
      if (Was == Now) continue;
      for (int i = w ? w : 2; i < w + 4; i++)
         if (BasicEmu.Ram[i] != C->Zp[i])
         {
            BasicEmu.Ram[i] = C->Zp[i];
            BasicEmuMarkDirty((uint16_t)i);
         }
   }
   if (C->Set & CBM_SET_A) Cpu->A = C->A;
   if (C->Set & CBM_SET_X) Cpu->X = C->X;
   if (C->Set & CBM_SET_Y) Cpu->Y = C->Y;
   uint8_t Flags = C->Set & (CBM_FLAG_C | CBM_FLAG_Z | CBM_FLAG_V | CBM_FLAG_N);
   Cpu->P = (uint8_t)((Cpu->P & ~Flags) | (C->P & Flags));
}

// FIN's text: from TXTPTR up to whatever stops a side-effect-free read, at most Max bytes
static BASIC_EMU_FN unsigned BasicEmuText(uint16_t From, uint8_t *Text, unsigned Max)
{
   unsigned Len = 0;
   while (Len < Max && BasicEmuPeek((uint16_t)(From + Len), &Text[Len])) Len++;
   return Len;
}

// A number and the spaces in it are nearly always shorter than BASIC_EMU_FIN_WINDOW; a longer
// one asks for more (CbmFloat_MoreText) and runs again on up to 255 bytes.
#define BASIC_EMU_FIN_WINDOW  32

CPU6502_INLINE uint8_t BasicEmuSetNZC(uint8_t P, uint8_t Reg, uint8_t M)
{
   uint8_t D = (uint8_t)(Reg - M);
   P &= (uint8_t)~(CPU6502_N | CPU6502_Z | CPU6502_C);
   return (uint8_t)(P | (D & CPU6502_N) | (D ? 0 : CPU6502_Z) | (Reg >= M ? CPU6502_C : 0));
}

CPU6502_INLINE uint8_t BasicEmuAdcV(uint8_t A, uint8_t M, uint8_t R) { return (~(A ^ M) & (A ^ R) & 0x80) ? CPU6502_V : 0; }

// The read of an (zp),Y that crosses a page takes a cycle more
#define BASIC_EMU_INDY(Lo, Y) (5u + ((unsigned)(Lo) + (Y) > 0xff))

// PTRGET's search of the simple variables, $B0E7-$B111, from VARTAB to ARYTAB for the name at
// $45/$46. Not answered: decimal mode, a read the bus would make, or the search running past
// $FFFF (the ROM's own path from there).
static BASIC_EMU_FN bool BasicEmuVarSearch(Cpu6502 *Cpu)
{
   if (Cpu->P & CPU6502_D) return false;
   const uint8_t *Zp = BasicEmuZp();
   uint8_t Lo = Zp[0x2d], Hi = Zp[0x2e], V = Cpu->P & CPU6502_V;
   uint32_t Cy = 2 + 3 + 3 + 3 + 3;
   bool Found;
   for (;;)
   {
      Cy += 3 + 3;
      if (Hi != Zp[0x30]) Cy += 3;
      else if (Lo == Zp[0x2f])
      {
         Cy += 2 + 3 + 4;
         Found = false;
         break;
      }
      else Cy += 2 + 3 + 2;
      uint16_t At = (uint16_t)(Lo | Hi << 8);
      uint8_t Name;
      if (!BasicEmuPeek(At, &Name)) return false;
      Cy += 3 + 5;
      if (Name == Zp[0x45])
      {
         if (!BasicEmuPeek((uint16_t)(At + 1), &Name)) return false;
         Cy += 2 + 3 + 2 + BASIC_EMU_INDY(Lo, 1);
         if (Name == Zp[0x46])
         {
            Cy += 3;
            Found = true;
            break;
         }
         Cy += 2 + 2;
      }
      else Cy += 3;
      Cy += 2 + 3 + 2;
      uint8_t Next = (uint8_t)(Lo + 7);
      V = BasicEmuAdcV(Lo, 7, Next);
      if (Next > Lo)
      {
         Lo = Next;
         Cy += 4;
         continue;
      }
      Lo = Next;
      if (!++Hi) return false;
      Cy += 2 + 2 + 4 + 3;
   }
   Cpu6502Write(0x10, 0);
   Cpu6502Write(0x5f, Lo);
   Cpu6502Write(0x60, Hi);
   Cpu->X = Hi;
   Cpu->A = Found ? Zp[0x46] : Lo;
   Cpu->Y = Found ? 1 : 0;
   Cpu->P = (uint8_t)((Cpu->P & ~(CPU6502_N | CPU6502_V)) | CPU6502_Z | CPU6502_C | V);
   Cpu->PC = Found ? 0xb185 : 0xb11d;
   Cpu->Cycles += Cy;
   return true;
}

// The search of the arrays, $B218-$B243, from ARYTAB to STREND for the name at $45/$46. Not
// answered: decimal mode, a read the bus would make, or a length that runs past $FFFF (the
// ROM's error).
static BASIC_EMU_FN bool BasicEmuAryScan(Cpu6502 *Cpu)
{
   if (Cpu->P & CPU6502_D) return false;
   const uint8_t *Zp = BasicEmuZp();
   uint8_t Lo = Zp[0x2f], Hi = Zp[0x30], Y = Cpu->Y, V = Cpu->P & CPU6502_V;
   uint32_t Cy = 3 + 3;
   bool Found;
   for (;;)
   {
      Cy += 3 + 3 + 3;
      if (Hi != Zp[0x32]) Cy += 3;
      else if (Lo == Zp[0x31])
      {
         Cy += 2 + 3 + 3;
         Found = false;
         break;
      }
      else Cy += 2 + 3 + 2;
      uint16_t At = (uint16_t)(Lo | Hi << 8);
      uint8_t Name, LenLo, LenHi;
      if (!BasicEmuPeek(At, &Name)) return false;
      Cy += 2 + 5 + 2 + 3;
      if (Name == Zp[0x45])
      {
         if (!BasicEmuPeek((uint16_t)(At + 1), &Name)) return false;
         Cy += 2 + 3 + BASIC_EMU_INDY(Lo, 1);
         if (Name == Zp[0x46])
         {
            Cy += 3;
            Found = true;
            break;
         }
         Cy += 2;
      }
      else Cy += 3;
      if (!BasicEmuPeek((uint16_t)(At + 2), &LenLo) || !BasicEmuPeek((uint16_t)(At + 3), &LenHi)) return false;
      unsigned Sum = (unsigned)Lo + LenLo;
      unsigned High = (unsigned)Hi + LenHi + (Sum >> 8);
      if (High > 0xff) return false;
      Cy += 2 + BASIC_EMU_INDY(Lo, 2) + 2 + 3 + 2 + 2 + BASIC_EMU_INDY(Lo, 3) + 3 + 3;
      V = BasicEmuAdcV(LenHi, Hi, (uint8_t)High);
      Lo = (uint8_t)Sum;
      Hi = (uint8_t)High;
      Y = 3;
   }
   Cpu6502Write(0x5f, Lo);
   Cpu6502Write(0x60, Hi);
   Cpu->X = Lo;
   Cpu->A = Found ? Zp[0x46] : Hi;
   Cpu->Y = Found ? 1 : Y;
   Cpu->P = (uint8_t)((Cpu->P & ~(CPU6502_N | CPU6502_V)) | CPU6502_Z | CPU6502_C | V);
   Cpu->PC = Found ? 0xb24d : 0xb261;
   Cpu->Cycles += Cy;
   return true;
}

// The array index multiply, $B355-$B37C: X/Y = $71/$72 times $28/A, and returns. Not answered:
// decimal mode, or a product over $FFFF (the ROM's error).
static BASIC_EMU_FN bool BasicEmuUmult(Cpu6502 *Cpu)
{
   if (Cpu->P & CPU6502_D) return false;
   const uint8_t *Zp = BasicEmuZp();
   uint16_t By = (uint16_t)(Zp[0x28] | Cpu->A << 8), Of = (uint16_t)(Zp[0x71] | Zp[0x72] << 8), Product = 0;
   uint8_t V = Cpu->P & CPU6502_V;
   uint32_t Cy = 3 + 2 + 3 + 2 + 2;
   for (int i = 0; i < 16; i++)
   {
      if (Product & 0x8000) return false;
      Product = (uint16_t)(Product << 1);
      Cy += 14 + 10;
      if (Of & 0x8000)
      {
         unsigned Low = (Product & 0xff) + (By & 0xff);
         unsigned High = (unsigned)(Product >> 8) + (By >> 8) + (Low >> 8);
         if (High > 0xff) return false;
         V = BasicEmuAdcV((uint8_t)(Product >> 8), (uint8_t)(By >> 8), (uint8_t)High);
         Product = (uint16_t)(High << 8 | (Low & 0xff));
         Cy += 2 + 18;
      }
      else Cy += 3;
      Of = (uint16_t)(Of << 1);
      Cy += 5 + (i < 15 ? 3 : 2);
   }
   Cpu6502Write(0x29, Cpu->A);
   Cpu6502Write(0x5d, 0);
   Cpu6502Write(0x71, 0);
   Cpu6502Write(0x72, 0);
   Cpu->X = (uint8_t)Product;
   Cpu->A = Cpu->Y = (uint8_t)(Product >> 8);
   Cpu->P = (uint8_t)((Cpu->P & ~(CPU6502_N | CPU6502_V | CPU6502_C)) | CPU6502_Z | V);
   Cpu->Cycles += Cy;
   Cpu6502Rts(Cpu);
   return true;
}

// CHRGET ($0073) or CHRGOT ($0079) as a JSR or JMP at PC reaches it. Not answered: CHRGET
// changed, or TXTPTR reaching a byte the bus would read.
static BASIC_EMU_FN bool BasicEmuChrget(Cpu6502 *Cpu, bool Jmp)
{
   const uint8_t *Zp = BasicEmuZp();
   for (int i = 0; i < 24; i++)
      if (i != 7 && i != 8 && Zp[0x73 + i] != BasicEmuChrgetCode[i]) return false;
   bool Get = BasicEmu.Basic[Cpu->PC + 1 - 0xa000] == 0x73;
   uint16_t Ptr = (uint16_t)(Zp[0x7a] | Zp[0x7b] << 8);
   uint32_t Cy = Jmp ? 3 : 6 + 6;
   uint8_t A;
   for (;;)
   {
      if (Get)
      {
         Ptr++;
         Cy += (Ptr & 0xff) ? 5 + 3 : 5 + 2 + 5;
      }
      Get = true;
      if (!BasicEmuPeek(Ptr, &A)) return false;
      Cy += 4 + 2;
      if (A >= 0x3a)
      {
         Cy += 3;
         Cpu->A = A;
         Cpu->P = BasicEmuSetNZC(Cpu->P, A, 0x3a);
         break;
      }
      Cy += 2 + 2;
      if (A == 0x20)
      {
         Cy += 3;
         continue;
      }
      Cy += 2 + 2 + 2 + 2 + 2;
      Cpu->A = A;
      Cpu->P |= CPU6502_C;
      Cpu6502Sbc(Cpu, 0x30);
      Cpu->P |= CPU6502_C;
      Cpu6502Sbc(Cpu, 0xd0);
      break;
   }
   if (Ptr != (uint16_t)(Zp[0x7a] | Zp[0x7b] << 8))
   {
      Cpu6502Write(0x7a, (uint8_t)Ptr);
      Cpu6502Write(0x7b, (uint8_t)(Ptr >> 8));
   }
   Cpu->Cycles += Cy;
   if (Jmp)
   {
      Cpu6502Rts(Cpu);
      return true;
   }
   uint16_t Return = (uint16_t)(Cpu->PC + 2);
   Cpu6502Write((uint16_t)(0x100 | Cpu->S), (uint8_t)(Return >> 8));
   Cpu6502Write((uint16_t)(0x100 | (uint8_t)(Cpu->S - 1)), (uint8_t)Return);
   Cpu->PC = (uint16_t)(Cpu->PC + 3);
   return true;
}

CPU6502_INLINE void BasicEmuHookTime(unsigned Id, uint32_t Began)
{
   uint32_t Ticks = (uint32_t)(BASIC_EMU_HOOK_CLOCK() - Began);
   BasicEmu.HookTicks += Ticks;
   BasicEmu.HookTicksBy[Id] += Ticks;
}

// Answers the hook at PC, or runs the instruction it patched over. False if PC is not a hook.
static BASIC_EMU_FN bool BasicEmuHook(Cpu6502 *Cpu)
{
   if (Cpu->PC < 0xa000 || Cpu->PC >= 0xc000 || (BasicEmuLines() & 3) != 3) return false;
   const uint8_t *Op = &BasicEmu.Basic[Cpu->PC - 0xa000];
   if (Op[0] != 0x02) return false;
   uint32_t Began = BASIC_EMU_HOOK_CLOCK();
   // only BasicEmuInit puts a JAM before $73 00 or $79 00: the ROM has none, nor do the other hooks
   if (Cpu->PC < 0xbffe && (Op[1] == 0x73 || Op[1] == 0x79) && Op[2] == 0)
   {
      bool Jmp = false;
      for (unsigned i = BASIC_EMU_CHRGET_SITES - BASIC_EMU_CHRGET_JMPS; i < BASIC_EMU_CHRGET_SITES; i++)
         Jmp |= BasicEmuChrgetSites[i] == Cpu->PC;
      BasicEmu.HookCalls[BasicEmuHook_Chrget]++;
      if (!BasicEmuChrget(Cpu, Jmp))
      {
         BasicEmu.HookNative[BasicEmuHook_Chrget]++;
         Cpu6502Exec(Cpu, Jmp ? 0x4c : 0x20);
      }
      BasicEmuHookTime(BasicEmuHook_Chrget, Began);
      return true;
   }
   unsigned Id = 0;
   while (Id < BasicEmuHook_Count && BasicEmuHookAddr[Id] != Cpu->PC) Id++;
   if (Id >= BasicEmuHook_Count) return false;
   if (Id >= BasicEmuHook_VarSearch)
   {
      bool Done = Id == BasicEmuHook_VarSearch ? BasicEmuVarSearch(Cpu)
                  : Id == BasicEmuHook_AryScan ? BasicEmuAryScan(Cpu)
                                               : BasicEmuUmult(Cpu);
      BasicEmu.HookCalls[Id]++;
      if (!Done)
      {
         BasicEmu.HookNative[Id]++;
         Cpu6502Exec(Cpu, BasicEmu.Original[Id]);
      }
      BasicEmuHookTime(Id, Began);
      return true;
   }

   CbmCpu *C = &BasicEmu.Cbm;
   BasicEmuToCbm(Cpu, C);
   CbmFloatResult Result = CbmFloat_Native;
   uint8_t Operand[5];
   uint16_t At = (uint16_t)(Cpu->A | Cpu->Y << 8);
   bool OperandOk = true;
   if (Id >= BasicEmuHook_FAdd && Id <= BasicEmuHook_FDiv)
      for (int i = 0; i < 5; i++) OperandOk &= BasicEmuPeek((uint16_t)(At + i), &Operand[i]);
   switch (Id)
   {
      case BasicEmuHook_FAddT: Result = CbmFAddT(C); break;
      case BasicEmuHook_FSubT: Result = CbmFSubT(C); break;
      case BasicEmuHook_FMultT: Result = CbmFMultT(C); break;
      case BasicEmuHook_FDivT: Result = CbmFDivT(C); break;
      case BasicEmuHook_FAdd: if (OperandOk) Result = CbmFAdd(C, Operand); break;
      case BasicEmuHook_FSub: if (OperandOk) Result = CbmFSub(C, Operand); break;
      case BasicEmuHook_FMult: if (OperandOk) Result = CbmFMult(C, Operand); break;
      case BasicEmuHook_FDiv: if (OperandOk) Result = CbmFDiv(C, Operand); break;
      case BasicEmuHook_Fin:
      {
         uint8_t Bytes[255];
         const uint16_t From = (uint16_t)(BasicEmu.Ram[0x7a] | BasicEmu.Ram[0x7b] << 8);
         CbmText Text = { Bytes, BasicEmuText(From, Bytes, BASIC_EMU_FIN_WINDOW), 0 };
         Result = CbmFinMemoized(C, &Text, &BasicEmu.FinMemo);
         if (Result == CbmFloat_MoreText && Text.Len == BASIC_EMU_FIN_WINDOW)
         {
            BasicEmuToCbm(Cpu, C);
            Text.Len = BasicEmuText(From, Bytes, sizeof Bytes);
            Text.Used = 0;
            Result = CbmFinMemoized(C, &Text, &BasicEmu.FinMemo);
         }
         break;
      }
      case BasicEmuHook_Qint: Result = CbmQint(C); break;
      case BasicEmuHook_Ayint: Result = CbmAyint(C); break;
   }
   BasicEmu.HookCalls[Id]++;
   if (Result == CbmFloat_Done)
   {
      BasicEmuFromCbm(Cpu, C);
      Cpu6502Rts(Cpu);
   }
   else
   {
      BasicEmu.HookNative[Id]++;
      Cpu6502Exec(Cpu, BasicEmu.Original[Id]);
   }
   BasicEmuHookTime(Id, Began);
   return true;
}

// Runs to Until, answering the hooks. Stops early, with PC on it, at a JAM that is not a hook
// or an opcode Cpu6502.h does not run (ANE, LXA).
static BASIC_EMU_FN __attribute__((unused)) Cpu6502Stop BasicEmuRun(Cpu6502 *Cpu, uint64_t Until)
{
   for (;;)
   {
      Cpu6502Stop Stop = Cpu6502Run(Cpu, Until);
      if (Stop != Cpu6502_Jam || !BasicEmuHook(Cpu)) return Stop;
   }
}

// Writes the dirty bytes in Addr..Addr+Len-1 to the C64 and clears them; returns how many.
// RAM under I/O stays dirty: the held 6510's port maps I/O there, so DMA would write the chip.
// Only giving the 6510 back, with its port set to RAM, reaches it.
static BASIC_EMU_FN unsigned BasicEmuFlushRange(uint32_t Addr, uint32_t Len)
{
   unsigned Count = 0;
   for (uint32_t End = Addr + Len; Addr < End && Addr < 0x10000;)
   {
      if (Addr >= 0xd000 && Addr < 0xe000)
      {
         Addr = 0xe000;
         continue;
      }
      uint8_t *D = &BasicEmu.Dirty[Addr >> 3];
      if (!*D && (Addr & 7) == 0 && Addr + 8 <= End)
      {
         Addr += 8;
         continue;
      }
      uint8_t Bit = (uint8_t)(1 << (Addr & 7));
      if (*D & Bit)
      {
         *D &= (uint8_t)~Bit;
         BasicEmuBusWrite((uint16_t)Addr, BasicEmu.Ram[Addr]);
         Count++;
      }
      Addr++;
   }
   return Count;
}

// The VIC sees RAM in its 16K bank, except the character ROM at $1000-$1FFF of banks 0 and 2
static BASIC_EMU_FN unsigned BasicEmuFlushVic(uint32_t Bank, uint32_t Offset, uint32_t Len)
{
   uint32_t End = Offset + Len;
   if ((Bank != 0 && Bank != 0x8000) || End <= 0x1000 || Offset >= 0x2000) return BasicEmuFlushRange(Bank + Offset, Len);
   unsigned Count = 0;
   if (Offset < 0x1000) Count += BasicEmuFlushRange(Bank + Offset, 0x1000 - Offset);
   if (End > 0x2000) Count += BasicEmuFlushRange(Bank + 0x2000, End - 0x2000);
   return Count;
}

// What the VIC displays, by the registers the 6502 last wrote: the screen, the character set or
// bitmap, and the enabled sprites. Returns how many bytes it wrote.
static BASIC_EMU_FN __attribute__((unused)) unsigned BasicEmuFlushVideo(void)
{
   const uint8_t *Io = BasicEmu.IoLast;
   uint32_t Bank = (uint32_t)(3 - (Io[0xd00] & 3)) << 14;  // $DD00, the bank's bits inverted
   uint8_t D018 = Io[0x018];
   uint32_t Screen = (uint32_t)(D018 >> 4) << 10;
   unsigned Count = BasicEmuFlushVic(Bank, Screen, 0x400);
   if (Io[0x011] & 0x20) Count += BasicEmuFlushVic(Bank, (D018 & 8) ? 0x2000 : 0, 8000);
   else Count += BasicEmuFlushVic(Bank, (uint32_t)((D018 >> 1) & 7) << 11, 0x800);
   for (int i = 0; i < 8; i++)
      if (Io[0x015] & (1 << i)) Count += BasicEmuFlushVic(Bank, (uint32_t)BasicEmu.Ram[Bank + Screen + 0x3f8 + i] << 6, 64);
   return Count;
}

// Every dirty byte DMA can reach, as handing the C64 back to its own CPU needs; returns how many
static BASIC_EMU_FN __attribute__((unused)) unsigned BasicEmuFlushAll(void) { return BasicEmuFlushRange(2, 0x10000 - 2); }

#endif
