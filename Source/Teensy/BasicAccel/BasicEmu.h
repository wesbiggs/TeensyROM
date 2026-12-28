// SPDX-License-Identifier: MIT
//
// A C64 run on the Teensy rather than by its own CPU, as TeensyCPU (IOH_TeensyCPU.c) runs it: the
// BASIC and KERNAL ROMs and the programs they load run in Cpu6502.h against a copy of the C64's
// RAM, and only what the C64's chips must see crosses the bus. While it runs, the real 6510 is
// held, as the REU holds it, or parked in a loop of its own.
//
//   - RAM is the copy here. Writes mark a dirty bitmap; BasicEmuFlushVideo writes the dirty bytes
//     the VIC can see (screen, character set or bitmap, sprites) to the C64, about once a frame,
//     and before a write to $DD00 or $D018 that flips what it shows.
//   - I/O ($D000-$DFFF while the 6510's port maps it in) goes to the bus, one access for each the
//     6502 makes, through two functions the includer defines (DMA on the board):
//
//       static inline uint8_t BasicEmuBusRead(uint16_t Addr);
//       static inline void BasicEmuBusWrite(uint16_t Addr, uint8_t Value);
//
//     The includer also defines Cpu6502IrqLine and Cpu6502TakeNmi (see Cpu6502.h): with the
//     6510 held or parked, nothing else answers the CIAs' and VIC's interrupts.
//   - The 6510's own port, $00/$01, is inside the CPU, where DMA cannot reach it, so it is
//     modeled here and decides the banking.
//   - BasicEmuInit patches a JAM over the first byte of each float routine CbmFloat.h ports, in
//     the copy of the ROM. Reaching one calls the C port with the 6502's registers, and returns
//     from the routine; if the port declines (the ROM raises an
//     error itself), the patched instruction runs and the ROM carries on. The C port takes far
//     fewer of the 6502's cycles than the ROM routine would, so where the 6502 is paced to a
//     speed, RomFloat leaves these routines to the ROM.
//   - The same way, BASIC's hottest loops outside the float routines are answered in C, leaving
//     the 6502 as the ROM's loop would, cycle count included: PTRGET, which reads a name and
//     finds its variable, the search of the variables alone for the names PTRGET leaves to the
//     ROM, the search of the arrays and the index multiply, MOVFM and MOVMF, which copy a float
//     between FAC and memory, and CHRGET, at each JSR or JMP to it from the BASIC ROM. CHRGET is
//     answered only while $0073-$008A hold the KERNAL's copy of it. A program that PEEKs one of
//     the patched ROM bytes reads the JAM.
//
// No cartridge is mapped (GAME and EXROM high). Nothing here keeps the C64's timing.
#ifndef BASIC_EMU_H
#define BASIC_EMU_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "CbmFloat.h"
#ifndef BASIC_EMU_NO_RUN_CACHE
#define CPU6502_RUN_CACHE
#endif
#define CPU6502_LOW_RAM
#include "Cpu6502.h"

// Where the code and the tables go: FLASHMEM and PROGMEM on the board. The state, 92 KB and
// 200 KB of Cpu6502.h's run cache, is a static, or with BASIC_EMU_ON_HEAP defined, wherever the
// includer points BasicEmuHeap. BASIC_EMU_NO_RUN_CACHE leaves the cache out.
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

typedef enum {
   BasicEmuHook_FAddT, BasicEmuHook_FSubT, BasicEmuHook_FMultT, BasicEmuHook_FDivT,
   BasicEmuHook_FAdd, BasicEmuHook_FSub, BasicEmuHook_FMult, BasicEmuHook_FDiv,
   BasicEmuHook_Fin, BasicEmuHook_Qint, BasicEmuHook_Ayint,
   BasicEmuHook_Poly1, BasicEmuHook_Poly2, BasicEmuHook_Log, BasicEmuHook_Sin, BasicEmuHook_Cos,
   BasicEmuHook_VarSearch, BasicEmuHook_AryScan, BasicEmuHook_Umult, BasicEmuHook_MovFM, BasicEmuHook_MovMF,
   BasicEmuHook_PtrGet,
   BasicEmuHook_Chrget,
   BasicEmuHook_Count
} BasicEmuHookId;

// the entries tools/basic-accel/float-cases.mjs ROUTINES names, then the loops; CHRGET's are
// BasicEmuChrgetSites
static const uint16_t BasicEmuHookAddr[BasicEmuHook_Count] BASIC_EMU_CONST = {
   0xb86a, 0xb853, 0xba2b, 0xbb12, 0xb867, 0xb850, 0xba28, 0xbb0f, 0xbcf3, 0xbc9b, 0xb1bf,
   0xe043, 0xe059, 0xb9ea, 0xe26b, 0xe264, 0xb0e7, 0xb218, 0xb355, 0xbba2, 0xbbd4, 0xb08b, 0,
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

#ifdef CPU6502_RUN_CACHE
// A found variable's search, BasicEmuVarSearch's outputs for its name. It holds while VARTAB and
// ARYTAB are as they were and the run cache has not flushed since (Flushes): the name bytes the
// search read are marked in the run cache's Code bitmap, so a write to one flushes it.
#define BASIC_EMU_VAR_SLOTS 64  // a power of two
typedef struct {
   uint32_t Flushes, Cy;
   uint16_t Name, VarTab, AryTab, At;
   uint8_t V;
   bool Used;
} BasicEmuVarSlot;
#endif

typedef struct {
   const uint8_t *ReadMap[256];  // each page as a read sees it, by the port; NULL where it is I/O
   uint8_t Ram[0x10000];         // $00 and $01 hold what the port reads, for ReadMap
   uint8_t Basic[0x2000], Kernal[0x2000], Chargen[0x1000];
   uint8_t Dirty[0x10000 / 8];   // a bit per byte, but for pages 0 and 1 (Dirty01)
   uint8_t Dirty01[0x200];       // the zero page and stack, a byte each: the 6502 writes them most
   uint8_t IoLast[0x1000];  // the last value the 6502 wrote to each I/O address
   uint8_t Ddr, Port;       // the 6510's $00 and $01
   uint8_t Original[BasicEmuHook_Count];  // the ROM byte each JAM replaced
   uint32_t HookCalls[BasicEmuHook_Count], HookNative[BasicEmuHook_Count];
   uint64_t HookTicks;  // BASIC_EMU_HOOK_CLOCK's ticks in the hooks
   uint64_t HookTicksBy[BasicEmuHook_Count];
   uint64_t HookEnd;    // the 6502's Cycles as the last hook answered left them
   // With RomFloat set, the float hooks leave their routines to the ROM, as a C port takes far
   // fewer of the 6502's cycles than the routine would: a speed paced by counted cycles then holds
   // for BASIC too. The other hooks count the ROM's cycles themselves.
   bool RomFloat;
   CbmFinMemo FinMemo;
#ifdef CPU6502_RUN_CACHE
   BasicEmuVarSlot VarSlot[BASIC_EMU_VAR_SLOTS];
   uint32_t VarHits;
   Cpu6502Cache Cache;
#endif
} BasicEmuState;

#ifdef BASIC_EMU_ON_HEAP
static BasicEmuState *BasicEmuHeap;
// const lets the compiler keep the pointer in a register: read as a plain global, every byte the
// 6502 stores might alias it, and Cpu6502Run reloaded it before every access. The compiler takes
// one function's calls as one value, so a function that sets BasicEmuHeap is noinline and reads
// BasicEmu only after setting it, or only before clearing it. always_inline would inline it
// before the compiler uses the const, and the reloads come back.
static inline __attribute__((const)) BasicEmuState *BasicEmuHeapP(void) { return BasicEmuHeap; }
#define BasicEmu (*BasicEmuHeapP())
#else
static BasicEmuState BasicEmu;
#endif

// The port's lines as the PLA sees them: an input bit is pulled up
CPU6502_INLINE uint8_t BasicEmuLines(void) { return (uint8_t)((BasicEmu.Port & BasicEmu.Ddr) | ~BasicEmu.Ddr); }
CPU6502_INLINE bool BasicEmuIoVisible(uint8_t L) { return (L & 3) && (L & 4); }

CPU6502_INLINE uint8_t *Cpu6502LowRam(void) { return BasicEmu.Ram; }  // pages below $A000 are always RAM
#ifdef CPU6502_RUN_CACHE
CPU6502_INLINE Cpu6502Cache *Cpu6502CacheOf(void) { return &BasicEmu.Cache; }
CPU6502_INLINE const uint8_t *Cpu6502Page(unsigned Page) { return BasicEmu.ReadMap[Page]; }
CPU6502_INLINE bool Cpu6502PageIsRam(unsigned Page) { return BasicEmu.ReadMap[Page] == &BasicEmu.Ram[Page << 8]; }
#endif

// A trap or its byte put back into BASIC's ROM copy, at Addr
CPU6502_INLINE void BasicEmuPatchBasic(uint16_t Addr, uint8_t Value)
{
   BasicEmu.Basic[Addr - 0xa000] = Value;
#ifdef CPU6502_RUN_CACHE
   Cpu6502CacheFlush(&BasicEmu.Cache);
#endif
}

// Every change to a RAM byte, the 6502's and DMA's, comes through here
CPU6502_INLINE void BasicEmuMarkDirty(uint16_t Addr)
{
   if (Addr < 0x200)  // no code is decoded there (Cpu6502CacheablePage)
   {
      BasicEmu.Dirty01[Addr] = 1;
      return;
   }
   BasicEmu.Dirty[Addr >> 3] |= (uint8_t)(1 << (Addr & 7));
#ifdef CPU6502_RUN_CACHE
   Cpu6502CacheWrote(Addr);
#endif
}

CPU6502_INLINE bool BasicEmuIsDirty(uint16_t Addr)
{
   return Addr < 0x200 ? BasicEmu.Dirty01[Addr] : (BasicEmu.Dirty[Addr >> 3] >> (Addr & 7)) & 1;
}

// Every byte dirty, as before a full flush that must leave the C64's RAM as the copy here
CPU6502_INLINE void BasicEmuMarkAllDirty(void)
{
   memset(BasicEmu.Dirty, 0xff, sizeof BasicEmu.Dirty);
   memset(BasicEmu.Dirty01, 1, sizeof BasicEmu.Dirty01);
}

// A page as the port's lines L map it for a read: RAM, a ROM, or NULL for I/O
static BASIC_EMU_FN const uint8_t *BasicEmuPageMap(unsigned Page, uint8_t L)
{
   if (Page >= 0xa0 && Page < 0xc0 && (L & 3) == 3) return &BasicEmu.Basic[(Page - 0xa0) << 8];
   if (Page >= 0xe0 && (L & 2)) return &BasicEmu.Kernal[(Page - 0xe0) << 8];
   if (Page >= 0xd0 && Page < 0xe0 && (L & 3)) return (L & 4) ? NULL : &BasicEmu.Chargen[(Page - 0xd0) << 8];
   return &BasicEmu.Ram[Page << 8];
}

// ReadMap and $00/$01 from the port, after a write to either
static BASIC_EMU_FN void BasicEmuRemap(void)
{
   uint8_t L = BasicEmuLines();
   for (unsigned Page = 0; Page < 256; Page++)
   {
      BasicEmu.ReadMap[Page] = BasicEmuPageMap(Page, L);
   }
   BasicEmu.Ram[0] = BasicEmu.Ddr;
   BasicEmu.Ram[1] = (uint8_t)((BasicEmu.Port & BasicEmu.Ddr) | (~BasicEmu.Ddr & 0x17));
#ifdef CPU6502_RUN_CACHE
   Cpu6502CacheRemapped();
#endif
}

// A read without side effects, for the hooks' operands: false where it would reach I/O
CPU6502_INLINE bool BasicEmuPeek(uint16_t Addr, uint8_t *Value)
{
   const uint8_t *Page = BasicEmu.ReadMap[Addr >> 8];
   if (!Page) return false;
   *Value = Page[Addr & 0xff];
   return true;
}

// BasicEmuPeek for CbmCpu.Peek, which needs its address
static BASIC_EMU_FN bool BasicEmuCbmPeek(uint16_t Addr, uint8_t *Value)
{
   return BasicEmuPeek(Addr, Value);
}

static BASIC_EMU_FN __attribute__((noinline)) uint8_t BasicEmuReadSlow(uint16_t Addr)
{
   return BasicEmuBusRead(Addr);
}

CPU6502_INLINE uint8_t Cpu6502Read(uint16_t Addr)
{
   const uint8_t *Page = BasicEmu.ReadMap[Addr >> 8];
   if (Page) return Page[Addr & 0xff];
   return BasicEmuReadSlow(Addr);
}

// Code runs from I/O only through Cpu6502Read; its last two bytes in a page may sit on another
// page's map
CPU6502_INLINE const uint8_t *Cpu6502Code(uint16_t PC)
{
   const uint8_t *Page = BasicEmu.ReadMap[PC >> 8];
   return Page && (PC & 0xff) <= 0xfd ? &Page[PC & 0xff] : NULL;
}

static BASIC_EMU_FN unsigned BasicEmuFlushVideo(void);

// A flip: a write that shows the VIC another bank, or another screen, character set or bitmap
// in its bank. The flush sends only what is shown, so until the next one the C64 would show that
// RAM stale, and a program that draws into a hidden buffer and then flips to it would show the
// frame before. A $D011 mode change waits for the frame's flush: BASIC's two-POKE switch to a
// bitmap at $2000 passes through one at $0000, which would send the zero page and the program.
CPU6502_INLINE bool BasicEmuFlips(uint16_t Addr, uint8_t Was, uint8_t Value)
{
   if (Addr == 0xdd00) return (Was ^ Value) & 3;
   return Addr == 0xd018 && Was != Value;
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
      uint8_t Was = BasicEmu.IoLast[Addr - 0xd000];
      BasicEmu.IoLast[Addr - 0xd000] = Value;
      if (BasicEmuFlips(Addr, Was, Value)) BasicEmuFlushVideo();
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
   memset(BasicEmu.Dirty01, 0, sizeof BasicEmu.Dirty01);
   memset(BasicEmu.IoLast, 0, sizeof BasicEmu.IoLast);
   memset(BasicEmu.HookCalls, 0, sizeof BasicEmu.HookCalls);
   memset(BasicEmu.HookNative, 0, sizeof BasicEmu.HookNative);
   BasicEmu.HookTicks = 0;
   memset(BasicEmu.HookTicksBy, 0, sizeof BasicEmu.HookTicksBy);
   memset(&BasicEmu.FinMemo, 0, sizeof BasicEmu.FinMemo);
   BasicEmu.RomFloat = false;
   BasicEmu.Ddr = 0x2f;
   BasicEmu.Port = 0x37;
#ifdef CPU6502_RUN_CACHE
   Cpu6502CacheReset(&BasicEmu.Cache);
   memset(BasicEmu.VarSlot, 0, sizeof BasicEmu.VarSlot);
   BasicEmu.VarHits = 0;
#endif
   BasicEmuRemap();
   for (int i = 0; i < BasicEmuHook_Count; i++)
   {
      if (!BasicEmuHookAddr[i]) continue;
      const uint16_t Addr = BasicEmuHookAddr[i];
      uint8_t *At = Addr >= 0xe000 ? &BasicEmu.Kernal[Addr - 0xe000] : &BasicEmu.Basic[Addr - 0xa000];
      BasicEmu.Original[i] = *At;
      if (Hooks & (1u << i)) *At = 0x02;  // JAM
   }
   if (Hooks & (1u << BasicEmuHook_Chrget))
      for (unsigned i = 0; i < BASIC_EMU_CHRGET_SITES; i++) BasicEmu.Basic[BasicEmuChrgetSites[i] - 0xa000] = 0x02;
}

// The hooks' registers and zero page in and out
// The zero page CbmFloat.h's arithmetic, QINT and AYINT read and write, $22-$70, out to the
// whole words BasicEmuFromCbm compares; an operand at A/Y elsewhere in the zero page needs all
// of it. Copying 84 bytes instead of 256 is a large part of a float hook's time.
#define BASIC_EMU_CBM_FIRST  0x20
#define BASIC_EMU_CBM_END    0x74

// The zero page from First up to End, and the registers, into C
static BASIC_EMU_FN void BasicEmuToCbm(const Cpu6502 *Cpu, CbmCpu *C, unsigned First, unsigned End)
{
   memcpy(&C->Zp[First], &BasicEmu.Ram[First], End - First);
   C->A = Cpu->A;
   C->X = Cpu->X;
   C->Y = Cpu->Y;
   C->P = Cpu->P;
   C->Set = 0;
}

static BASIC_EMU_FN void BasicEmuFromCbm(Cpu6502 *Cpu, const CbmCpu *C, unsigned First, unsigned End)
{
   // a word at a time: byte by byte, the compare took most of a float hook's time on the TR+
   for (unsigned w = First; w < End; w += 4)
   {
      uint32_t Was, Now;
      memcpy(&Was, &BasicEmu.Ram[w], 4);
      memcpy(&Now, &C->Zp[w], 4);
      if (Was == Now) continue;
      for (unsigned i = w < 2 ? 2 : w; i < w + 4; i++)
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
// $FFFF (the ROM's own path from there). A variable found is remembered (BasicEmuVarSlot), so
// the next search for it skips the walk: a program's hot variables are its last created.
static BASIC_EMU_FN bool BasicEmuVarSearch(Cpu6502 *Cpu)
{
   if (Cpu->P & CPU6502_D) return false;
   const uint8_t *Zp = BasicEmu.Ram;
   uint8_t Lo = Zp[0x2d], Hi = Zp[0x2e], V = Cpu->P & CPU6502_V;
   uint32_t Cy = 2 + 3 + 3 + 3 + 3;
   bool Found;
#ifdef CPU6502_RUN_CACHE
   const uint16_t VarTab = (uint16_t)(Lo | Hi << 8), AryTab = (uint16_t)(Zp[0x2f] | Zp[0x30] << 8);
   const uint16_t Key = (uint16_t)(Zp[0x45] | Zp[0x46] << 8);
   BasicEmuVarSlot *Slot = &BasicEmu.VarSlot[(Key ^ Key >> 7) & (BASIC_EMU_VAR_SLOTS - 1)];
   if (Slot->Used && Slot->Name == Key && Slot->VarTab == VarTab && Slot->AryTab == AryTab &&
       Slot->Flushes == BasicEmu.Cache.Flushes)
   {
      Lo = (uint8_t)Slot->At;
      Hi = (uint8_t)(Slot->At >> 8);
      if (Slot->At != VarTab) V = Slot->V;
      Cy = Slot->Cy;
      Found = true;
      BasicEmu.VarHits++;
      goto Done;
   }
#endif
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
#ifdef CPU6502_RUN_CACHE
   // Below $0200 the write check does not look; from $A000 a ROM can be banked over the names
   if (Found && VarTab >= 0x200 && (uint16_t)(Lo | Hi << 8) < 0x9fff)
   {
      const uint16_t At = (uint16_t)(Lo | Hi << 8);
      uint8_t *Code = BasicEmu.Cache.Code;
      for (uint32_t a = VarTab; a <= At; a += 7)
      {
         Code[a >> 3] |= (uint8_t)(1 << (a & 7));
         Code[(a + 1) >> 3] |= (uint8_t)(1 << ((a + 1) & 7));
      }
      *Slot = (BasicEmuVarSlot){ BasicEmu.Cache.Flushes, Cy, Key, VarTab, AryTab, At, V, true };
   }
Done:
#endif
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
   const uint8_t *Zp = BasicEmu.Ram;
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
   const uint8_t *Zp = BasicEmu.Ram;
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

// MOVFM, $BBA2-$BBC6: FAC = the five bytes at A/Y. Not answered: one of them the bus would read.
static BASIC_EMU_FN bool BasicEmuMovFM(Cpu6502 *Cpu)
{
   static const uint8_t To[5] BASIC_EMU_CONST = { 0x61, 0x66, 0x63, 0x64, 0x65 };
   const uint16_t Ptr = (uint16_t)(Cpu->A | Cpu->Y << 8);
   for (int i = 0; i < 5; i++)
      if (!BasicEmu.ReadMap[(uint16_t)(Ptr + i) >> 8]) return false;
   uint32_t Cy = 3 + 3 + 2 + 6 * 3 + 4 * 2 + 2 + 3;
   Cpu6502Write(0x22, Cpu->A);
   Cpu6502Write(0x23, Cpu->Y);
   uint8_t Value = 0;
   for (int Y = 4; Y >= 0; Y--)
   {
      Value = Cpu6502Read((uint16_t)(Ptr + Y));
      Cy += BASIC_EMU_INDY(Cpu->A, Y);
      Cpu6502Write(To[Y], Value);
      if (Y == 1) Cpu6502Write(0x62, Value | 0x80);
   }
   Cpu6502Write(0x70, 0);
   Cpu->A = Value;
   Cpu->Y = 0;
   Cpu->P = (uint8_t)((Cpu->P & ~(CPU6502_N | CPU6502_Z)) | (Value & CPU6502_N) | (Value ? 0 : CPU6502_Z));
   Cpu->Cycles += Cy;
   Cpu6502Rts(Cpu);
   return true;
}

// MOVMF, $BBD4-$BBFB: the five bytes at X/Y = FAC, rounded by $BC1B and $B96F. Not answered: a
// rounding that carries out of the mantissa ($B938), or a store to the port, to I/O, or over
// the pointer at $22/$23 that the stores go through.
static BASIC_EMU_FN bool BasicEmuMovMF(Cpu6502 *Cpu)
{
   const uint8_t *Zp = BasicEmu.Ram;
   const uint16_t Ptr = (uint16_t)(Cpu->X | Cpu->Y << 8);
   for (int i = 0; i < 5; i++)
   {
      const uint16_t At = (uint16_t)(Ptr + i);
      if (At < 2 || At == 0x22 || At == 0x23 || ((uint16_t)(At - 0xd000) < 0x1000 && !BasicEmu.ReadMap[At >> 8])) return false;
   }
   unsigned Carry = 0;  // how many of $65, $64, $63, $62 the rounding INCs
   if (Zp[0x61] && (Zp[0x70] & 0x80))
   {
      Carry = 1;
      while (Carry < 4 && Zp[0x66 - Carry] == 0xff) Carry++;
      if (Carry == 4 && Zp[0x62] == 0xff) return false;
   }
   const uint16_t Top = (uint16_t)(0x100 | Cpu->S), Next = (uint16_t)(0x100 | (uint8_t)(Cpu->S - 1));
   Cpu6502Write(Top, 0xbb);  // JSR $BC1B's return, $BBD6
   Cpu6502Write(Next, 0xd6);
   uint32_t Cy = 6 + 3;
   uint8_t P = Cpu->P;
   if (!Zp[0x61]) Cy += 3 + 6;
   else
   {
      const uint8_t Round = Zp[0x70];
      Cy += 2 + 5;
      P = (uint8_t)((P & ~CPU6502_C) | Round >> 7);
      Cpu6502Write(0x70, (uint8_t)(Round << 1));
      if (!Carry) Cy += 3 + 6;
      else
      {
         Cpu6502Write((uint16_t)(0x100 | (uint8_t)(Cpu->S - 2)), 0xbc);  // JSR $B96F's from inside $BC1B, $BC25
         Cpu6502Write((uint16_t)(0x100 | (uint8_t)(Cpu->S - 3)), 0x25);
         for (unsigned i = 1; i <= Carry; i++) Cpu6502Write((uint16_t)(0x66 - i), (uint8_t)(Zp[0x66 - i] + 1));
         Cy += 2 + 6 + 5 * Carry + 2 * (Carry - 1) + (Carry < 4 ? 3 : 0) + 6 + 3 + 6;
      }
   }
   Cpu6502Write(0x22, Cpu->X);
   Cpu6502Write(0x23, Cpu->Y);
   Cpu6502Write((uint16_t)(Ptr + 4), Zp[0x65]);
   Cpu6502Write((uint16_t)(Ptr + 3), Zp[0x64]);
   Cpu6502Write((uint16_t)(Ptr + 2), Zp[0x63]);
   Cpu6502Write((uint16_t)(Ptr + 1), (uint8_t)((Zp[0x66] | 0x7f) & Zp[0x62]));
   const uint8_t A = Zp[0x61];
   Cpu6502Write(Ptr, A);
   Cpu6502Write(0x70, 0);
   Cy += 3 + 3 + 2 + 3 * (3 + 6 + 2) + (3 + 2 + 3 + 6 + 2) + (3 + 6) + 3;
   Cpu->A = A;
   Cpu->Y = 0;
   Cpu->P = (uint8_t)((P & ~(CPU6502_N | CPU6502_Z)) | (A & CPU6502_N) | (A ? 0 : CPU6502_Z));
   Cpu->Cycles += Cy;
   Cpu6502Rts(Cpu);
   return true;
}

CPU6502_INLINE bool BasicEmuChrgetIntact(void)
{
   for (int i = 0; i < 24; i++)
      if (i != 7 && i != 8 && BasicEmu.Ram[0x73 + i] != BasicEmuChrgetCode[i]) return false;
   return true;
}

// CHRGET's body (Get) or CHRGOT's from *Ptr, TXTPTR: A and its flags into Cpu, its cycles but for
// the call's and RTS's onto *Cy. False where TXTPTR reaches a byte the bus would read.
static BASIC_EMU_FN bool BasicEmuChrScan(Cpu6502 *Cpu, bool Get, uint16_t *Ptr, uint32_t *Cy)
{
   uint8_t A;
   for (;;)
   {
      if (Get)
      {
         ++*Ptr;
         *Cy += (*Ptr & 0xff) ? 5 + 3 : 5 + 2 + 5;
      }
      Get = true;
      if (!BasicEmuPeek(*Ptr, &A)) return false;
      *Cy += 4 + 2;
      if (A >= 0x3a)
      {
         *Cy += 3;
         Cpu->A = A;
         Cpu->P = BasicEmuSetNZC(Cpu->P, A, 0x3a);
         return true;
      }
      *Cy += 2 + 2;
      if (A == 0x20)
      {
         *Cy += 3;
         continue;
      }
      *Cy += 2 + 2 + 2 + 2 + 2;
      Cpu->A = A;
      Cpu->P |= CPU6502_C;
      Cpu6502Sbc(Cpu, 0x30);
      Cpu->P |= CPU6502_C;
      Cpu6502Sbc(Cpu, 0xd0);
      return true;
   }
}

// CHRGET ($0073) or CHRGOT ($0079) as a JSR or JMP at PC reaches it. Not answered: CHRGET
// changed, or TXTPTR reaching a byte the bus would read.
static BASIC_EMU_FN bool BasicEmuChrget(Cpu6502 *Cpu, bool Jmp)
{
   const uint8_t *Zp = BasicEmu.Ram;
   if (!BasicEmuChrgetIntact()) return false;
   const bool Get = BasicEmu.Basic[Cpu->PC + 1 - 0xa000] == 0x73;
   uint16_t Ptr = (uint16_t)(Zp[0x7a] | Zp[0x7b] << 8);
   uint32_t Cy = Jmp ? 3 : 6 + 6;
   if (!BasicEmuChrScan(Cpu, Get, &Ptr, &Cy)) return false;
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

CPU6502_INLINE void BasicEmuNz(Cpu6502 *R, uint8_t V)
{
   R->P = (uint8_t)((R->P & ~(CPU6502_N | CPU6502_Z)) | (V & CPU6502_N) | (V ? 0 : CPU6502_Z));
}

// $B113 ISLETC, from its JSR: C set for A..Z
CPU6502_INLINE void BasicEmuIsLetter(Cpu6502 *R, uint32_t *Cy)
{
   R->P = BasicEmuSetNZC(R->P, R->A, 0x41);
   if (!(R->P & CPU6502_C))
   {
      *Cy += 6 + 2 + 3 + 6;
      return;
   }
   *Cy += 6 + 2 + 2 + 2 + 2 + 2 + 6;
   Cpu6502Sbc(R, 0x5b);
   R->P |= CPU6502_C;
   Cpu6502Sbc(R, 0xa5);
}

// $B08B PTRGET: the name at TXTPTR into $45/$46, then the variable's address into $47/$48 by the
// search VarSearch answers. Back to the ROM for a variable not there yet ($B11D, from the
// search) and for an array ($B1D1); not answered at all: decimal mode, CHRGET changed, a name
// the ROM calls a syntax error, or text the bus would read.
static BASIC_EMU_FN bool BasicEmuPtrGet(Cpu6502 *Cpu)
{
   if ((Cpu->P & CPU6502_D) || !BasicEmuChrgetIntact()) return false;
   const uint8_t *Zp = BasicEmu.Ram;
   Cpu6502 R = *Cpu;
   const uint16_t TxtPtr = (uint16_t)(Zp[0x7a] | Zp[0x7b] << 8);
   uint16_t Ptr = TxtPtr, Ret;  // Ret: what the last JSR from here pushed
   uint8_t Type = 0, Int = 0, Name1;
   uint32_t Cy = 2 + 12;
   R.X = 0;
   if (!BasicEmuChrScan(&R, false, &Ptr, &Cy)) return false;
   Cy += 3 + 3 + 12;
   Name1 = R.A;
   BasicEmuChrScan(&R, false, &Ptr, &Cy);
   BasicEmuIsLetter(&R, &Cy);
   if (!(R.P & CPU6502_C)) return false;
   Cy += 3 + 2 + 3 + 3 + 12;
   R.X = 0;
   if (!BasicEmuChrScan(&R, true, &Ptr, &Cy)) return false;
   Ret = 0xb0a7;
   bool Alnum = !(R.P & CPU6502_C);
   if (Alnum) Cy += 3;
   else
   {
      Cy += 2;
      BasicEmuIsLetter(&R, &Cy);
      Ret = 0xb0ac;
      Alnum = R.P & CPU6502_C;
      Cy += Alnum ? 2 : 3;
   }
   if (Alnum)
   {
      R.X = R.A;
      Cy += 2;
      for (;;)
      {
         Cy += 12;
         if (!BasicEmuChrScan(&R, true, &Ptr, &Cy)) return false;
         Ret = 0xb0b2;
         if (!(R.P & CPU6502_C))
         {
            Cy += 3;
            continue;
         }
         Cy += 2;
         BasicEmuIsLetter(&R, &Cy);
         Ret = 0xb0b7;
         if (R.P & CPU6502_C)
         {
            Cy += 3;
            continue;
         }
         Cy += 2;
         break;
      }
   }
   R.P = BasicEmuSetNZC(R.P, R.A, 0x24);
   Cy += 2;
   bool Suffix = true;
   if (R.A == 0x24)
   {
      Type = 0xff;
      Cy += 2 + 2 + 3 + 3;
   }
   else
   {
      Cy += 3;
      R.P = BasicEmuSetNZC(R.P, R.A, 0x25);
      Cy += 2;
      if (R.A != 0x25)
      {
         Cy += 3;
         Suffix = false;
      }
      else
      {
         if (Zp[0x10]) return false;
         Int = 0x80;
         Name1 |= 0x80;
         Cy += 2 + 3 + 2 + 2 + 3 + 3 + 3;
      }
   }
   if (Suffix)
   {
      R.X |= 0x80;
      Cy += 2 + 2 + 2 + 12;
      if (!BasicEmuChrScan(&R, true, &Ptr, &Cy)) return false;
      Ret = 0xb0da;
   }
   const uint8_t Name2 = R.X;
   R.A |= Zp[0x10];
   R.P |= CPU6502_C;
   Cpu6502Sbc(&R, 0x28);
   Cy += 3 + 2 + 3 + 2;
   const bool Array = !R.A;
   Cy += Array ? 2 + 3 : 3;

   Cpu6502Write(0x0c, 0);
   Cpu6502Write(0x0d, Type);
   Cpu6502Write(0x0e, Int);
   Cpu6502Write(0x45, Name1);
   Cpu6502Write(0x46, Name2);
   Cpu6502Write((uint16_t)(0x100 | R.S), (uint8_t)(Ret >> 8));
   Cpu6502Write((uint16_t)(0x100 | (uint8_t)(R.S - 1)), (uint8_t)Ret);
   if (Ptr != TxtPtr)
   {
      Cpu6502Write(0x7a, (uint8_t)Ptr);
      Cpu6502Write(0x7b, (uint8_t)(Ptr >> 8));
   }
   R.Cycles += Cy;
   R.PC = Array ? 0xb1d1 : 0xb0e7;
   *Cpu = R;
   if (Array || !BasicEmuVarSearch(Cpu) || Cpu->PC != 0xb185) return true;

   // $B185: VARPNT = the variable's value, past its name
   Cpu->A = Zp[0x5f];
   Cpu->P &= (uint8_t)~CPU6502_C;
   Cpu6502Adc(Cpu, 2);
   Cpu->Y = Zp[0x60];
   Cpu->Cycles += 3 + 2 + 2 + 3 + 3 + 3 + 3;
   if (Cpu->P & CPU6502_C)
   {
      Cpu->Y++;
      Cpu->Cycles++;
   }
   BasicEmuNz(Cpu, Cpu->Y);
   Cpu6502Write(0x47, Cpu->A);
   Cpu6502Write(0x48, Cpu->Y);
   Cpu6502Rts(Cpu);
   return true;
}

CPU6502_INLINE void BasicEmuHookTime(unsigned Id, uint32_t Began)
{
   uint32_t Ticks = (uint32_t)(BASIC_EMU_HOOK_CLOCK() - Began);
   BasicEmu.HookTicks += Ticks;
   BasicEmu.HookTicksBy[Id] += Ticks;
}

// BasicEmuHookAddr's index of PC, or BasicEmuHook_Count; by compares in code rather than a
// search of the table, which the firmware keeps in flash
static inline BASIC_EMU_FN unsigned BasicEmuHookAt(uint16_t PC)
{
   switch (PC)
   {
      case 0xb86a: return BasicEmuHook_FAddT;
      case 0xb853: return BasicEmuHook_FSubT;
      case 0xba2b: return BasicEmuHook_FMultT;
      case 0xbb12: return BasicEmuHook_FDivT;
      case 0xb867: return BasicEmuHook_FAdd;
      case 0xb850: return BasicEmuHook_FSub;
      case 0xba28: return BasicEmuHook_FMult;
      case 0xbb0f: return BasicEmuHook_FDiv;
      case 0xbcf3: return BasicEmuHook_Fin;
      case 0xbc9b: return BasicEmuHook_Qint;
      case 0xb1bf: return BasicEmuHook_Ayint;
      case 0xe043: return BasicEmuHook_Poly1;
      case 0xe059: return BasicEmuHook_Poly2;
      case 0xb9ea: return BasicEmuHook_Log;
      case 0xe26b: return BasicEmuHook_Sin;
      case 0xe264: return BasicEmuHook_Cos;
      case 0xb0e7: return BasicEmuHook_VarSearch;
      case 0xb218: return BasicEmuHook_AryScan;
      case 0xb355: return BasicEmuHook_Umult;
      case 0xbba2: return BasicEmuHook_MovFM;
      case 0xbbd4: return BasicEmuHook_MovMF;
      case 0xb08b: return BasicEmuHook_PtrGet;
      default: return BasicEmuHook_Count;
   }
}

// Whether the CHRGET site at PC is one of BasicEmuChrgetSites' JMPs
static inline BASIC_EMU_FN bool BasicEmuChrgetJmp(uint16_t PC)
{
   return PC == 0xa801 || PC == 0xaea5 || PC == 0xaf05 || PC == 0xb7aa;
}

// Answers the hook at PC, or runs the instruction it patched over. False if PC is not a hook.
static BASIC_EMU_FN bool BasicEmuHook(Cpu6502 *Cpu)
{
   // the KERNAL's hooks, POLY, SIN and COS, call BASIC's routines, so they too need BASIC in
   if (Cpu->PC < 0xa000 || (Cpu->PC >= 0xc000 && Cpu->PC < 0xe000) || (BasicEmuLines() & 3) != 3) return false;
   const uint8_t *Op = Cpu->PC >= 0xe000 ? &BasicEmu.Kernal[Cpu->PC - 0xe000] : &BasicEmu.Basic[Cpu->PC - 0xa000];
   if (Op[0] != 0x02) return false;
   uint32_t Began = BASIC_EMU_HOOK_CLOCK();
   // only BasicEmuInit puts a JAM before $73 00 or $79 00: the ROM has none, nor do the other hooks
   if (Cpu->PC < 0xbffe && (Op[1] == 0x73 || Op[1] == 0x79) && Op[2] == 0)
   {
      const bool Jmp = BasicEmuChrgetJmp(Cpu->PC);
      BasicEmu.HookCalls[BasicEmuHook_Chrget]++;
      if (!BasicEmuChrget(Cpu, Jmp))
      {
         BasicEmu.HookNative[BasicEmuHook_Chrget]++;
         Cpu6502Exec(Cpu, Jmp ? 0x4c : 0x20);
      }
      BasicEmuHookTime(BasicEmuHook_Chrget, Began);
      return true;
   }
   const unsigned Id = BasicEmuHookAt(Cpu->PC);
   if (Id >= BasicEmuHook_Count) return false;
   if (Id >= BasicEmuHook_VarSearch)
   {
      bool Done;
      switch (Id)
      {
         case BasicEmuHook_VarSearch: Done = BasicEmuVarSearch(Cpu); break;
         case BasicEmuHook_AryScan: Done = BasicEmuAryScan(Cpu); break;
         case BasicEmuHook_Umult: Done = BasicEmuUmult(Cpu); break;
         case BasicEmuHook_MovFM: Done = BasicEmuMovFM(Cpu); break;
         case BasicEmuHook_PtrGet: Done = BasicEmuPtrGet(Cpu); break;
         default: Done = BasicEmuMovMF(Cpu); break;
      }
      BasicEmu.HookCalls[Id]++;
      if (!Done)
      {
         BasicEmu.HookNative[Id]++;
         Cpu6502Exec(Cpu, BasicEmu.Original[Id]);
      }
      BasicEmuHookTime(Id, Began);
      return true;
   }

   if (BasicEmu.RomFloat)   // the float routines and the functions, run in the ROM
   {
      Cpu6502Exec(Cpu, BasicEmu.Original[Id]);
      return true;
   }
   CbmCpu Cbm;  // on the stack, in DTCM on the Teensy: the 6502's run between hooks evicts RAM2 from the cache
   CbmCpu *C = &Cbm;
   C->Peek = BasicEmuCbmPeek;
   CbmFloatResult Result = CbmFloat_Native;
   uint8_t Operand[5];
   uint16_t At = (uint16_t)(Cpu->A | Cpu->Y << 8);
   // FIN, the functions (SIN writes $12, INT $07, and POLY's table may be anywhere), and an operand
   // with any of its 5 bytes in the zero page, $FFFF wrapping
   const bool Whole = Id == BasicEmuHook_Fin || (Id >= BasicEmuHook_Poly1 && Id <= BasicEmuHook_Cos) ||
                      (Id >= BasicEmuHook_FAdd && Id <= BasicEmuHook_FDiv && (uint16_t)(At + 4) < 0x104);
   const unsigned First = Whole ? 0 : BASIC_EMU_CBM_FIRST, End = Whole ? 256 : BASIC_EMU_CBM_END;
   BasicEmuToCbm(Cpu, C, First, End);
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
            BasicEmuToCbm(Cpu, C, First, End);
            Text.Len = BasicEmuText(From, Bytes, sizeof Bytes);
            Text.Used = 0;
            Result = CbmFinMemoized(C, &Text, &BasicEmu.FinMemo);
         }
         break;
      }
      case BasicEmuHook_Qint: Result = CbmQint(C); break;
      case BasicEmuHook_Ayint: Result = CbmAyint(C); break;
      case BasicEmuHook_Poly1: Result = CbmPoly1(C); break;
      case BasicEmuHook_Poly2: Result = CbmPoly2(C); break;
      case BasicEmuHook_Log: Result = CbmLog(C); break;
      case BasicEmuHook_Sin: Result = CbmSin(C); break;
      case BasicEmuHook_Cos: Result = CbmCos(C); break;
   }
   BasicEmu.HookCalls[Id]++;
   if (Result == CbmFloat_Done)
   {
      BasicEmuFromCbm(Cpu, C, First, End);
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
      BasicEmu.HookEnd = Cpu->Cycles;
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
      if (Addr < 0x200)
      {
         if (BasicEmu.Dirty01[Addr])
         {
            BasicEmu.Dirty01[Addr] = 0;
            BasicEmuBusWrite((uint16_t)Addr, BasicEmu.Ram[Addr]);
            Count++;
         }
         Addr++;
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
