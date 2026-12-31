// SPDX-License-Identifier: MIT
// KeyboardGrab.h and KeyboardPark.h on a C64 or C128 with a CPU that runs a program, both CIAs' ports and
// NMI, a keyboard, two joysticks and the raster register.  The CPU makes an instruction for every look at the
// clock.
//   key C R 0|1    release or press the key in column C, row R
//   joy1|joy2 MASK lines pulled low, in hex
//   cia PRA DDRA DDRB   what the program left there, in hex
//   machine c64|c128|c64mode   a C64, a C128, a C128 in C64 mode
//   port DDR DATA  the C64's $00 and $01, in hex
//   mmu CR         the C128's $FF00, in hex
//   hidden         a DMA sees neither the MMU nor the RAM below $0400 that the CPU does (its bank's, not the common one)
//   fast           2 MHz, on a C128
//   kernal other   a KERNAL with an NMI entry of its own
//   flip N HEX     after N instructions the program sets $01 (or $FF00) to HEX, and from then on toggles it
//   deaf 0|1       the CPU takes no NMI
//   cia2           CIA 2's interrupt comes due
//   every N        and again every N instructions, if N isn't 0
//   halt vector|soft   the grab's DMA halts the CPU in an NMI of CIA 2's, between the two bytes of $FFFA or ($0318)
//   soft HEX       where ($0318) goes
//   jam            ($0318) goes to an illegal instruction
//   slow           ($0318) goes to a handler that takes its time before it reads $DD0D
//   ezflash        the program runs from the cartridge's RAM in IO2, at $DF90
//   reu MS         an REU transfer holds the CPU, and thread mode, right after /NMI goes down
//   swift 0|1      a SwiftLink byte is waiting, with /NMI down for it
//   busy 0|1       another DMA user holds the bus
//   dead 0|1       PHI2 stopped
//   pause 0|1      the pause command
//   wait MS / peek (another command's read)
//   reset          what loop() does to the bus for doReset, with Teensy.ino's own ReleaseC64ForReset
//   grab / scan / end / state / cpu / run N (instructions)
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define FLASHMEM
#define FASTRUN
#define MASKEDRUN
#define PROGMEM
#define PSTR(S) S
enum DMA_Trans_RnW { DMA_READ = true, DMA_WRITE = false };
enum DMA_Addr_Mode { DMA_ADDR_FIXED = true, DMA_ADDR_INCREMENT = false };
enum { DMA_S_DisableReady, DMA_S_ActiveReady, DMA_S_TransferReady, DMA_S_TransferExecuting, DMA_S_TransferComplete, DMA_S_Parked };
enum { IOH_None, IOH_Swiftlink, IOH_SwiftlinkLite };
#define SwiftStatusIRQ 0x80

struct stcIOHandlers { void (*IO2Hndlr)(uint8_t Address, bool R_Wn); };
static stcIOHandlers None = { nullptr }, Swift = { nullptr }, *IOHandler[] = { &None, &Swift, &Swift };
static uint8_t CurrentIOHandler = IOH_None, SwiftRegStatus;

enum Machines { C64, C128, C64Mode };
static Machines Machine = C64;
static uint8_t DMA_State, Keys[8], Joy1, Joy2, Ram[65536], Was[65536], Rom[8192];
static uint8_t PRA = 0x7F, DDRA = 0xFF, DDRB;
static int Starts;
static bool isFrozen, KeepC64Parked, Dead, DMALine, Unsafe;
static uint32_t Now, Cycle;

static uint8_t A = 0x12, X = 0x34, Y = 0x56, S = 0xF0, P = 0x2B;   // C, Z off, D and V as they come
static uint16_t PC = 0x1000;
static uint8_t Ddr = 0x2F, Data = 0x37, Mmu, Speed = 0xFC, LowestS = 0xFF;
static bool Deaf, Cia2Due, TRNmi, NmiWas, NmiEdge;
static int FlipIn = -1;
static uint8_t FlipTo;
static uint8_t IO2Data, EzRam[256];
static uint32_t Every, EveryIn, ReuMs, HeldMs, HeldCalls;
static uint16_t HalfAt, HaltIn;     // the CPU has the low byte at HalfAt and goes on with the high one
static uint8_t HalfLow;

static uint8_t Port() { return (Data | ~Ddr) & 0x3F; }
static bool Native() { return Machine == C128; }
static bool IOIn() { return Native() ? !(Mmu & 1) : (Port() & 4) && (Port() & 3); }
static bool KernalIn() { return Native() ? !(Mmu & 0x30) : Port() & 2; }
static void NmiLine()
{
   const bool Low = TRNmi || Cia2Due;
   if (Low && !NmiWas) NmiEdge = true;
   NmiWas = Low;
}
#define SetNMIAssert   (TRNmi = true, NmiLine(), HeldMs = ReuMs, ReuMs = 0)
#define NMIIsAsserted  TRNmi
#define SetNMIDeassert (TRNmi = false, NmiLine())
#define SetLEDOn (void)0
#define SetDMADeassert DMALine = false
#define Fab04_FullDMACapable
static void DataPortWriteWaitLog(uint8_t Value) { IO2Data = Value; }
static uint8_t DataPortWaitRead() { return IO2Data; }
static void EzFlashIO2(uint8_t At, bool Read)
{
   if (Read) IO2Data = EzRam[At];
   else EzRam[At] = IO2Data;
}

static bool KeyParked();
static uint8_t PinsA() { return (PRA | ~DDRA) & ~Joy2; }
static uint8_t PinsB()
{
   uint8_t Low = Joy1;
   for (int Col = 0; Col < 8; Col++) if (!(PinsA() >> Col & 1)) Low |= Keys[Col];
   return ~Low;   // the program's PRB is all ones
}

static bool Hidden, ByDMA;

static uint8_t Access(uint16_t At, bool Read, uint8_t Value)
{
   if (Hidden && ByDMA && At < 0x0400)
   {
      static uint8_t Low[0x0400];
      if (!Read) Low[At] = Value;
      return Low[At];
   }
   if (Native() && At == 0xFF00 && !(Hidden && ByDMA)) { if (!Read) Mmu = Value; return Mmu; }
   if ((At & 0xF000) == 0xD000 && IOIn())
   {
      uint8_t *Reg = At == 0xDC00 ? &PRA : At == 0xDC02 ? &DDRA : At == 0xDC03 ? &DDRB : nullptr;
      if (At >> 8 == 0xDF)
      {
         IO2Data = Read ? 0xFF : Value;
         if (IOHandler[CurrentIOHandler]->IO2Hndlr) IOHandler[CurrentIOHandler]->IO2Hndlr(At, Read);
         return IO2Data;
      }
      if (!Read)
      {
         if (Reg) *Reg = Value;
         if (At == 0xD030 && Machine != C64) Speed = 0xFC | Value;
         return 0;
      }
      if (At == 0xD012) return Cycle / 63;
      if (At == 0xD030) return Machine == C64 ? 0xFF : Speed;
      if (At >= 0xD020 && At <= 0xD02E) return 0xF0 | (At & 7);
      if (Hidden && ByDMA && At >> 8 == 0xD5) return 0xFF;
      if (Native() && At == 0xD500) return Mmu;
      if (Native() && At == 0xD50B) return 0x20;
      if (At == 0xDC00) return PinsA();
      if (At == 0xDC01) return PinsB();
      if (At == 0xDD0D) { const bool Due = Cia2Due; Cia2Due = false; NmiLine(); return Due ? 0x81 : 0; }
      return Reg ? *Reg : 0;
   }
   if (!Read && Native() && At >= 0x0400 && At < 0x0430) { printf("written past a C128's common RAM\n"); exit(1); }
   if (!Read) return Ram[At] = Value;
   return At >= 0xE000 && KernalIn() ? Rom[At - 0xE000] : Ram[At];
}

static uint8_t Get(uint16_t At) { return At == 0 && !Native() ? Ddr : At == 1 && !Native() ? Port() | 0xC0 : Access(At, true, 0); }
static void Put(uint16_t At, uint8_t Value)
{
   if (At == 0 && !Native()) Ddr = Value;
   else if (At == 1 && !Native()) Data = Value;
   else Access(At, false, Value);
}
static void Push(uint8_t Value) { if (S < LowestS) LowestS = S; Put(0x100 + S--, Value); }
static uint8_t Pull() { return Get(0x100 + ++S); }
static uint8_t NZ(uint8_t Value) { P = (P & ~0x82) | (Value & 0x80) | (Value ? 0 : 2); return Value; }

static void Step()
{
   if (DMALine || Dead) return;
   Cycle += 4;
   if (Every && ++EveryIn >= Every) { EveryIn = 0; Cia2Due = true; NmiLine(); }
   if (HalfAt)
   {
      PC = HalfLow | Get(HalfAt + 1) << 8;
      HalfAt = 0;
      return;
   }
   if (FlipIn > 0 && --FlipIn == 0)
   {
      uint8_t &To = Native() ? Mmu : Data, Old = To;
      To = FlipTo;
      FlipTo = Old;
      FlipIn = 300;
   }
   if (NmiEdge && !Deaf)
   {
      NmiEdge = false;
      Push(PC >> 8); Push(PC); Push((P & ~0x10) | 0x20);
      P |= 4;
      PC = Get(0xFFFA) | Get(0xFFFB) << 8;
      return;
   }
   const uint8_t Op = Get(PC++);
   if (HaltIn == 0x0318 && Op == 0x6C) { HalfAt = HaltIn; HaltIn = 0; HalfLow = Get(HalfAt); return; }
   const auto Imm = [] { return Get(PC++); };
   const auto Abs = [&] { const uint8_t Lo = Imm(); return (uint16_t)(Lo | Imm() << 8); };
   switch (Op)
   {
      case 0x08: Push(P | 0x30); break;
      case 0x09: A = NZ(A | Imm()); break;
      case 0x10: { const int8_t By = Imm(); if (!(P & 0x80)) PC += By; break; }
      case 0x29: A = NZ(A & Imm()); break;
      case 0x38: P |= 1; break;
      case 0x40: P = (Pull() & ~0x10) | 0x20; PC = Pull(); PC |= Pull() << 8; break;
      case 0x48: Push(A); break;
      case 0x4C: PC = Abs(); break;
      case 0x68: A = NZ(Pull()); break;
      case 0x6C: { const uint16_t At = Abs(); PC = Get(At) | Get(At + 1) << 8; break; }
      case 0x78: P |= 4; break;
      case 0x85: Put(Imm(), A); break;
      case 0x8A: A = NZ(X); break;
      case 0x8D: Put(Abs(), A); break;
      case 0x8E: Put(Abs(), X); break;
      case 0x98: A = NZ(Y); break;
      case 0x9A: S = X; break;
      case 0xA2: X = NZ(Imm()); break;
      case 0xA5: A = NZ(Get(Imm())); break;
      case 0xA8: Y = NZ(A); break;
      case 0xA9: A = NZ(Imm()); break;
      case 0xAA: X = NZ(A); break;
      case 0xAD: A = NZ(Get(Abs())); break;
      case 0xBA: X = NZ(S); break;
      case 0xBD: A = NZ(Get(Abs() + X)); break;
      case 0xCA: X = NZ(X - 1); break;
      case 0xD8: P &= ~8; break;
      case 0xE8: X = NZ(X + 1); break;
      case 0xE9:
      {
         if (P & 8) { printf("SBC in decimal mode\n"); exit(1); }
         const int Sum = A - Imm() - !(P & 1);
         P = (P & ~1) | (Sum >= 0);
         A = NZ(Sum);
         break;
      }
      case 0xEA: break;
      case 0xEE: { const uint16_t At = Abs(); Put(At, Get(At) + 1); break; }   // without the flags, so the program keeps its own
      default: printf("crashed: $%02x at $%04x\n", Op, PC - 1); exit(1);
   }
}

static void Held() { if (HeldMs && ++HeldCalls == 2) { Now += HeldMs * 1000; HeldMs = HeldCalls = 0; } }
[[maybe_unused]] static uint32_t micros() { Held(); Step(); return Now++; }
static uint32_t millis() { return Now / 1000; }
static void delay(uint32_t mS) { for (int i = 0; i < 100; i++) Step(); Now += mS * 1000; }
static void delayMicroseconds(uint32_t uS) { Held(); for (uint32_t i = 0; i < uS; i++) Step(); Now += uS; }
#define __disable_irq() (void)0
#define __enable_irq() (void)0
static bool HostIsC128() { return Machine != C64; }

static bool HoldC64()
{
   if (Dead) return false;
   Starts++;
   DMALine = true;
   DMA_State = DMA_S_TransferReady;
   return true;
}

struct DMAStep { DMA_Trans_RnW RnW; uint16_t Addr; uint8_t *Buf; uint16_t Len; };
static bool Transfer(const DMAStep *Steps, uint8_t Num, bool Fixed)
{
   if (Dead) { DMALine = false; DMA_State = DMA_S_DisableReady; return false; }
   ByDMA = true;
   for (; Num; Num--, Steps++) for (uint32_t i = 0; i < Steps->Len; i++, Cycle++)
   {
      const uint16_t At = Fixed ? Steps->Addr : Steps->Addr + i;
      if (Steps->RnW) Steps->Buf[i] = Access(At, true, 0);
      else Access(At, false, Steps->Buf[i]);
   }
   ByDMA = false;
   return true;
}
static bool StepsDMA(const DMAStep *Steps, uint8_t Num, bool Safe, uint8_t End, bool ThenNMI, const uint8_t *Expect = nullptr)
{
   if (!Safe && !DMALine && !KeyParked()) Unsafe = true;
   if (Safe && !HaltIn) for (int i = 0; i < 5; i++) Step();   // the program goes on until there is a safe cycle
   if (FlipIn > 0 && Expect) FlipIn = 1, Step();   // the program banks at the worst moment
   if (HaltIn && Expect)
   {
      Cia2Due = true;
      NmiLine();
      if (HaltIn == 0x0318) while (HaltIn) Step();
      else
      {
         NmiEdge = false;
         Push(PC >> 8); Push(PC); Push((P & ~0x10) | 0x20);
         P |= 4;
         HalfAt = HaltIn;
         HalfLow = Get(HalfAt);
         HaltIn = 0;
      }
   }
   if (!Transfer(Steps, Expect ? 1 : Num, false)) return false;
   if (Expect && !memcmp(Steps->Buf, Expect, 2)) Transfer(Steps + 1, Num - 1, false);
   else if (Expect) ThenNMI = false;
   if (ThenNMI) SetNMIAssert;
   DMALine = End == DMA_S_TransferReady;
   DMA_State = End;
   return true;
}

static bool PerformDMA(DMA_Trans_RnW RnW, uint16_t Addr, uint8_t *Buf, uint32_t Len, DMA_Addr_Mode Fixed)
{
   const DMAStep Step = { RnW, Addr, Buf, (uint16_t)Len };
   const bool Parked = DMA_State == DMA_S_Parked;
   if (Parked && !KeyParked()) Unsafe = true;
   if (!Parked && (!KeepC64Parked || (DMA_State != DMA_S_TransferReady && DMA_State != DMA_S_TransferComplete))) Starts++;
   if (!Transfer(&Step, 1, Fixed)) return false;
   if (Parked) return true;
   DMALine = true;
   DMA_State = DMA_S_TransferComplete;
   return true;
}

static bool CloseDMA()
{
   if (KeepC64Parked) return DMA_State == DMA_S_TransferComplete || DMA_State == DMA_S_TransferReady || DMA_State == DMA_S_Parked;
   DMALine = false;
   DMA_State = DMA_S_DisableReady;
   return !Dead;
}

#include "../KeyboardGrab.h"
#include "ReleaseC64ForReset.inc"   // cut from Teensy.ino by the test

// In a loop that only reads, where a transfer may take the bus at any time
static bool KeyParked()
{
   return Get(PC) == 0x4C && (Get(PC + 1) | Get(PC + 2) << 8) == PC;
}

static void SetUp()
{
   const uint8_t Program[] = { 0xEE, 0x00, 0x20, 0x4C, 0x00, 0x10 };   // INC $2000, JMP $1000
   const uint8_t OnNmi[] = { 0x48, 0xAD, 0x0D, 0xDD, 0xEE, 0x01, 0x20, 0x68, 0x40 };   // counts CIA 2's in $2001
   for (uint32_t At = 0; At < sizeof Ram; At++) Ram[At] = At * 7 + (At >> 8);
   memcpy(Ram + 0x1000, Program, sizeof Program);
   memcpy(Ram + 0x1100, OnNmi, sizeof OnNmi);
   Ram[0x2000] = Ram[0x2001] = 0;
   Ram[0x0318] = Ram[0xFFFA] = 0x00;
   Ram[0x0319] = Ram[0xFFFB] = 0x11;
   const uint8_t C64Nmi[] = { 0x78, 0x6C, 0x18, 0x03 };
   const uint8_t C128Nmi[] = { 0x78, 0x48, 0x8A, 0x48, 0x98, 0x48, 0xAD, 0x00, 0xFF, 0x48, 0xA9, 0x00, 0x8D, 0x00, 0xFF, 0x6C, 0x18, 0x03 };
   const uint8_t C128End[] = { 0x68, 0x8D, 0x00, 0xFF, 0x68, 0xA8, 0x68, 0xAA, 0x68, 0x40 };
   memset(Rom, 0xEA, sizeof Rom);
   if (Native())
   {
      memcpy(Rom + 0x1F05, C128Nmi, sizeof C128Nmi);
      memcpy(Rom + 0x1F33, C128End, sizeof C128End);
      const uint8_t End[] = { 0xAD, 0x0D, 0xDD, 0xEE, 0x01, 0x20, 0x4C, 0x33, 0xFF };   // the KERNAL's rule for ($0318): end at $FF33
      memcpy(Ram + 0x1100, End, sizeof End);
      const uint8_t Own[] = { 0x48, 0xAD, 0x0D, 0xDD, 0xEE, 0x01, 0x20, 0x68, 0x40 };
      memcpy(Ram + 0x1200, Own, sizeof Own);
      Ram[0xFFFB] = 0x12;
      Rom[0x1FFA] = 0x05; Rom[0x1FFB] = 0xFF;
   }
   else
   {
      memcpy(Rom + 0x1E43, C64Nmi, sizeof C64Nmi);
      Rom[0x1FFA] = 0x43; Rom[0x1FFB] = 0xFE;
   }
   memcpy(Was, Ram, sizeof Ram);
}

int main()
{
   char Cmd[10], Arg[10];
   SetUp();
   while (scanf("%9s", Cmd) == 1)
   {
      unsigned A1, B, C;
      if (!strcmp(Cmd, "key") && scanf("%u %u %u", &A1, &B, &C) == 3) Keys[A1] = (Keys[A1] & ~(1 << B)) | C << B;
      else if (!strcmp(Cmd, "joy1") && scanf("%x", &A1) == 1) Joy1 = A1;
      else if (!strcmp(Cmd, "joy2") && scanf("%x", &A1) == 1) Joy2 = A1;
      else if (!strcmp(Cmd, "cia") && scanf("%x %x %x", &A1, &B, &C) == 3) { PRA = A1; DDRA = B; DDRB = C; }
      else if (!strcmp(Cmd, "machine") && scanf("%9s", Arg) == 1)
      {
         Machine = !strcmp(Arg, "c128") ? C128 : !strcmp(Arg, "c64mode") ? C64Mode : C64;
         SetUp();
      }
      else if (!strcmp(Cmd, "port") && scanf("%x %x", &A1, &B) == 2) { Ddr = A1; Data = B; }
      else if (!strcmp(Cmd, "mmu") && scanf("%x", &A1) == 1) Mmu = A1;
      else if (!strcmp(Cmd, "hidden")) Hidden = true;
      else if (!strcmp(Cmd, "fast")) Speed = 0xFD;
      else if (!strcmp(Cmd, "kernal") && scanf("%9s", Arg) == 1)
      {
         const uint8_t Other[] = { 0x48, 0x68, 0x40 };
         memcpy(Rom + 0x1E43, Other, sizeof Other);
      }
      else if (!strcmp(Cmd, "flip") && scanf("%u %x", &A1, &B) == 2) { FlipIn = A1; FlipTo = B; }
      else if (!strcmp(Cmd, "deaf") && scanf("%u", &A1) == 1) Deaf = A1;
      else if (!strcmp(Cmd, "cia2")) { Cia2Due = true; NmiLine(); }
      else if (!strcmp(Cmd, "every") && scanf("%u", &A1) == 1) Every = A1;
      else if (!strcmp(Cmd, "halt") && scanf("%9s", Arg) == 1) HaltIn = strcmp(Arg, "soft") ? 0xFFFA : 0x0318;
      else if (!strcmp(Cmd, "soft") && scanf("%x", &A1) == 1)
      {
         for (uint8_t i = 0; i < 9; i++) Ram[A1 + i] = Was[A1 + i] = Ram[0x1100 + i];
         Ram[0x0318] = Was[0x0318] = A1;
         Ram[0x0319] = Was[0x0319] = A1 >> 8;
      }
      else if (!strcmp(Cmd, "jam"))
      {
         Ram[0x0318] = Was[0x0318] = 0x00;
         Ram[0x0319] = Was[0x0319] = 0x19;
         Ram[0x1900] = Was[0x1900] = 0x02;
      }
      else if (!strcmp(Cmd, "slow"))
      {
         memset(Ram + 0x1700, 0xEA, 20);
         const uint8_t End[] = { 0x4C, 0x00, 0x11 };
         memcpy(Ram + 0x1714, End, sizeof End);
         Ram[0x0319] = 0x17;
         memcpy(Was, Ram, 0x1800);
      }
      else if (!strcmp(Cmd, "ezflash"))
      {
         const uint8_t Code[] = { 0xEE, 0x00, 0x20, 0xEE, 0x80, 0xDF, 0x4C, 0x90, 0xDF };   // INC $2000, INC $DF80, JMP $DF90
         memcpy(EzRam + 0x90, Code, sizeof Code);
         None.IO2Hndlr = &EzFlashIO2;
         PC = 0xDF90;
      }
      else if (!strcmp(Cmd, "reu") && scanf("%u", &A1) == 1) ReuMs = A1;
      else if (!strcmp(Cmd, "swift") && scanf("%u", &A1) == 1)
      {
         CurrentIOHandler = IOH_Swiftlink;
         SwiftRegStatus = A1 ? SwiftStatusIRQ : 0;
         if (A1) SetNMIAssert;
         else SetNMIDeassert;
      }
      else if (!strcmp(Cmd, "busy") && scanf("%u", &A1) == 1) { DMALine = A1; DMA_State = A1 ? DMA_S_ActiveReady : DMA_S_DisableReady; }
      else if (!strcmp(Cmd, "dead") && scanf("%u", &A1) == 1) Dead = A1;
      else if (!strcmp(Cmd, "wait") && scanf("%u", &A1) == 1) { Now += A1 * 1000; KeyGrabCheckHost(); }
      else if (!strcmp(Cmd, "run") && scanf("%u", &A1) == 1) while (A1--) Step();
      else if (!strcmp(Cmd, "pause") && scanf("%u", &A1) == 1)
      {  // as SerUSBIO.ino has it
         if (KeyGrabTakesPause(A1)) continue;
         isFrozen = A1;
         DMALine = A1;
         DMA_State = A1 ? DMA_S_TransferReady : DMA_S_DisableReady;
      }
      else if (!strcmp(Cmd, "peek")) { uint8_t V; PerformDMA(DMA_READ, 0x0400, &V, 1, DMA_ADDR_INCREMENT); CloseDMA(); }
      else if (!strcmp(Cmd, "reset")) { PRA = DDRA = DDRB = 0; ReleaseC64ForReset(); }
      else if (!strcmp(Cmd, "grab"))
      {
         const char *Why = KeyGrabStart();
         KeyGrab.AskedmS = millis();
         printf("%s\n", Why ? Why : "ok");
      }
      else if (!strcmp(Cmd, "scan"))
      {
         uint8_t Cols[8];
         if (!KeyGrabScan(Cols)) { printf("failed\n"); continue; }
         for (uint8_t Col : Cols) printf("%02x", Col);
         printf("\n");
      }
      else if (!strcmp(Cmd, "end")) printf("%s\n", KeyGrabEnd() ? "ok" : "failed");
      else if (!strcmp(Cmd, "state"))
      {
         int Dirty = 0;
         for (uint32_t At = 0; At < sizeof Ram; At++)
            if (At != 0x2000 && At != 0x2001 && !(At > 0x100u + 0xF0 - 52 && At <= 0x100u + 0xF0)) Dirty += Ram[At] != Was[At];
         printf("%s%s cia %02x %02x %02x ram %d starts %d%s\n",
                DMALine ? "held" : PC >= 0x1000 && PC < 0x1010 ? "running" : "parked",
                isFrozen ? " frozen" : "", PRA, DDRA, DDRB, Dirty, Starts, Unsafe ? " UNSAFE" : "");
      }
      else if (!strcmp(Cmd, "cpu"))
      {
         const uint8_t Before = Ram[0x2000];
         for (int i = 0; i < 20; i++) Step();
         printf("%02x %02x %02x %02x %02x bank %02x %02x speed %02x %s nmis %d low %02x%s\n", A, X, Y, S, P,
                Native() ? Mmu : Ddr, Native() ? 0 : Data, Speed, Ram[0x2000] != Before ? "goes on" : "stuck", Ram[0x2001], LowestS,
                NmiWas ? " NMI low" : "");
      }
      else return 1;
   }
}
