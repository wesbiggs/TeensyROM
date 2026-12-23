// SPDX-License-Identifier: MIT
// Host harness for Task Switching's core (IO_Handlers/TaskSwitchCore.h): a 6510 with the cycles that matter to the freeze (every
// bus read and write, dummy ones included, for the opcodes the test programs and the stub use) runs a program, gets frozen the way
// the firmware freezes it, runs the stub from the TR's ROMH image in Ultimax, and is restored over another program. Each check
// prints "ok <name>" or "fail <name>: <why>"; the exit status is the number of failures. Run by task-switch.test.js.

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "../MinimalBoot/Common/IO_Handlers/TaskSwitchCore.h"

static int Failures = 0;
static void Check(bool Ok, const char *Name, const std::string &Why = "")
{
   if (Ok) printf("ok %s\n", Name);
   else { printf("fail %s: %s\n", Name, Why.c_str()); Failures++; }
}

static std::string Hex(unsigned v, int w = 4) { char b[16]; snprintf(b, sizeof b, "$%0*X", w, v); return b; }

// ---- The machine ----------------------------------------------------------------------------------------------------------
// RAM, the 6510 port, and the cartridge side as the firmware sets it: Ultimax serves $E000-$FFFF from the stub image. The freeze
// snoop sees every cycle, as isrPHI2 calls it, and its actions are done before the next cycle, as the pins change in the cycle.
struct Machine
{
   uint8_t  RAM[65536];
   uint8_t  DDR = 0x2F, Port = 0x37;
   uint8_t  A = 0, X = 0, Y = 0, S = 0xFF, P = 0x24;
   uint16_t PC = 0;
   bool     Ultimax = false, NMILine = false, NMIPrev = false, NMIPending = false, IRQLine = false;
   uint8_t  Stub[TS_StubSize];
   TSFreeze F;
   bool     Snooping = false;      // the freeze snoop holds fBusSnoop
   std::vector<std::string> Log;   // what the bus did, for failure messages
   int      Cycles = 0;
   uint16_t LastFetch = 0;
   bool     DoneSeen = false;
   int      GameOffBeforeFetchOf = -1;   // the PC of the first opcode fetch after Ultimax went off
   bool     WatchGameOff = false;
   uint16_t DF3EWrites = 0;
   int      Interrupts = 0;
   uint8_t  IntA = 0, IntX = 0, IntY = 0, IntS = 0, IntP = 0;   // the CPU as it took its first interrupt
   uint16_t IntPC = 0;

   Machine() { memset(RAM, 0, sizeof RAM); TS_StubBuild(Stub); memset(&F, 0, sizeof F); }

   uint8_t Peek(uint16_t a) const
   {
      if (a == 0) return DDR;
      if (a == 1) return (uint8_t)((Port & DDR) | (0x17 & ~DDR));   // inputs read high (bit 5 too: the cassette motor line)
      if (Ultimax && a >= 0xE000) return Stub[a & TS_StubMask];
      return RAM[a];
   }

   void Snoop(uint16_t a, bool R_Wn, uint8_t d)
   {
      if (!Snooping) return;
      const uint8_t Act = TS_FreezeStep(&F, a, R_Wn, TS_NeedsData(&F, R_Wn) ? d : 0);
      if (Act & tsaNMIOn) NMILine = true;
      if (Act & tsaNMIOff) NMILine = false;
      if (Act & tsaGameOn) Ultimax = true;
      if (Act & tsaGameOff) { Ultimax = false; WatchGameOff = true; }
      if (Act & tsaDone) { Snooping = false; DoneSeen = true; }
   }

   uint8_t Read(uint16_t a, bool Fetch = false)
   {
      const uint8_t d = Peek(a);
      if (Fetch) { LastFetch = a; if (WatchGameOff) { GameOffBeforeFetchOf = a; WatchGameOff = false; } }
      Snoop(a, true, d);
      Cycles++;
      // an NMI is an edge, sampled on every cycle
      if (NMILine && !NMIPrev) NMIPending = true;
      NMIPrev = NMILine;
      return d;
   }
   void Write(uint16_t a, uint8_t d)
   {
      if (a == 0) DDR = d;
      else if (a == 1) Port = d;
      if (!(Ultimax && ((a >= 0x1000 && a < 0x8000) || a >= 0xA000)) && !(a >= 0xD000 && a < 0xE000)) RAM[a] = d;
      if ((a & 0xFFFE) == 0xDF3E) DF3EWrites++;
      Snoop(a, false, d);
      Cycles++;
      if (NMILine && !NMIPrev) NMIPending = true;
      NMIPrev = NMILine;
   }

   void Push(uint8_t d) { Write(0x0100 | S, d); S--; }
   uint8_t Pull() { S++; return Read(0x0100 | S); }
   void SetNZ(uint8_t v) { P = (uint8_t)((P & ~0x82) | (v & 0x80) | (v == 0 ? 0x02 : 0)); }

   // The interrupt sequence: two reads of PC, the three pushes, the vector
   void Interrupt(uint16_t Vector)
   {
      if (Interrupts++ == 0) { IntA = A; IntX = X; IntY = Y; IntS = S; IntP = P; IntPC = PC; }
      Read(PC); Read(PC);
      Push((uint8_t)(PC >> 8)); Push((uint8_t)PC); Push((uint8_t)(P & ~0x10));
      P |= 0x04;
      // the 6502 takes the NMI's vector for a sequence an NMI reaches before the vector fetch
      if (NMIPending) { Vector = 0xFFFA; NMIPending = false; }
      const uint8_t lo = Read(Vector), hi = Read(Vector + 1);
      PC = (uint16_t)(lo | (hi << 8));
   }

   // One instruction, then an interrupt if one is pending (as the 6502 polls at an instruction's end)
   bool Step()
   {
      const uint8_t op = Read(PC++, true);
      uint16_t a;
      uint8_t v;
      switch (op)
      {
         case 0xEA: Read(PC); break;                                                    // NOP
         case 0x78: Read(PC); P |= 0x04; break;                                         // SEI
         case 0x58: Read(PC); P &= ~0x04; break;                                        // CLI
         case 0xA9: A = Read(PC++); SetNZ(A); break;                                    // LDA #
         case 0xA2: X = Read(PC++); SetNZ(X); break;                                    // LDX #
         case 0xA0: Y = Read(PC++); SetNZ(Y); break;                                    // LDY #
         case 0x09: A |= Read(PC++); SetNZ(A); break;                                   // ORA #
         case 0x29: A &= Read(PC++); SetNZ(A); break;                                   // AND #
         case 0xA5: a = Read(PC++); A = Read(a); SetNZ(A); break;                       // LDA zp
         case 0x85: a = Read(PC++); Write(a, A); break;                                 // STA zp
         case 0xAD: a = Read(PC++); a |= Read(PC++) << 8; A = Read(a); SetNZ(A); break;  // LDA abs
         case 0x8D: a = Read(PC++); a |= Read(PC++) << 8; Write(a, A); break;           // STA abs
         case 0x8E: a = Read(PC++); a |= Read(PC++) << 8; Write(a, X); break;           // STX abs
         case 0x8C: a = Read(PC++); a |= Read(PC++) << 8; Write(a, Y); break;           // STY abs
         case 0xEE: a = Read(PC++); a |= Read(PC++) << 8; v = Read(a); Write(a, v); v++; Write(a, v); SetNZ(v); break;  // INC abs
         case 0x4C: a = Read(PC++); a |= Read(PC++) << 8; PC = a; break;                // JMP abs
         case 0x20: a = Read(PC++); Read(0x0100 | S); Push((uint8_t)(PC >> 8)); Push((uint8_t)PC); a |= Read(PC) << 8; PC = a; break;  // JSR
         case 0x60: Read(PC); Read(0x0100 | S); a = Pull(); a |= Pull() << 8; Read(a); PC = (uint16_t)(a + 1); break;  // RTS
         case 0x9A: Read(PC); S = X; break;                                             // TXS
         case 0xE8: Read(PC); X++; SetNZ(X); break;                                     // INX
         case 0xC8: Read(PC); Y++; SetNZ(Y); break;                                     // INY
         case 0xF0: case 0xD0:                                                          // BEQ, BNE
         {
            const int8_t off = (int8_t)Read(PC++);
            const bool Take = (op == 0xF0) == ((P & 0x02) != 0);
            if (Take)
            {
               Read(PC);
               const uint16_t To = (uint16_t)(PC + off);
               if ((To & 0xFF00) != (PC & 0xFF00)) Read((uint16_t)((PC & 0xFF00) | (To & 0xFF)));
               PC = To;
            }
            break;
         }
         case 0x40: Read(PC); Read(0x0100 | S); P = (uint8_t)((Pull() & ~0x10) | 0x20); a = Pull(); a |= Pull() << 8; PC = a; break;  // RTI
         default: printf("fail emulator: opcode $%02X at %s\n", op, Hex(PC - 1).c_str()); Failures++; return false;
      }
      if (NMIPending) Interrupt(0xFFFA);
      else if (IRQLine && !(P & 0x04)) Interrupt(0xFFFE);
      return true;
   }

   void Load(uint16_t At, std::initializer_list<uint8_t> Bytes) { for (uint8_t b : Bytes) RAM[At++] = b; }

   // The firmware's TS_Freeze: arm, then run until the stub spins
   bool Freeze(int MaxSteps = 200)
   {
      memset(&F, 0, sizeof F);
      F.Phase = tspWaitRead;
      Snooping = true;
      for (int i = 0; i < MaxSteps && F.Phase != tspReady; i++) if (!Step()) return false;
      return F.Phase == tspReady;
   }
};

// A program with the cycles that look most like the pushes: JSR (two writes in a row), INC abs (two), stores next to each other
static void LoadTestProgram(Machine &M)
{
   M.Load(0x1000, {
      0xA2, 0x11,             // 1000 LDX #$11
      0xA0, 0x22,             // 1002 LDY #$22
      0xEE, 0x00, 0x20,       // 1004 INC $2000
      0x20, 0x20, 0x10,       // 1007 JSR $1020
      0xA9, 0x5A,             // 100A LDA #$5A
      0x8D, 0x01, 0x20,       // 100C STA $2001
      0xE8,                   // 100F INX
      0xC8,                   // 1010 INY
      0x4C, 0x04, 0x10,       // 1011 JMP $1004
   });
   M.Load(0x1020, {
      0xEE, 0x02, 0x20,       // 1020 INC $2002
      0xA9, 0x33,             // 1023 LDA #$33
      0x60,                   // 1025 RTS
   });
   M.PC = 0x1000;
   M.S = 0xF7;
   M.P = 0x20;
}

struct CPUState { uint8_t A, X, Y, S, P; uint16_t PC; };

// ---- Checks ---------------------------------------------------------------------------------------------------------------

static void CheckStubLayout()
{
   uint8_t Img[TS_StubSize];
   TS_StubBuild(Img);
   bool Vec = true;
   for (int v = 0xFA; v <= 0xFE; v += 2) Vec &= Img[v] == 0x00 && Img[v + 1] == 0xE0;
   Check(Vec, "the NMI, reset and IRQ vectors all point at the stub's start, $E000");
   Check(Img[TS_OfsLoop] == 0xAD && Img[TS_OfsLoop + 1] == TS_OfsGo && Img[TS_OfsLoop + 2] == 0xFF &&
         Img[TS_OfsLoop + 3] == 0xF0 && (uint8_t)(TS_OfsLoop + 5 + (int8_t)Img[TS_OfsLoop + 4]) == TS_OfsLoop,
         "the spin reads the go byte and branches back to itself");
   Check(Img[TS_OfsFinal] == 0xA2 && Img[TS_OfsRTI] == 0x40 && Img[TS_OfsGo] == 0, "the final instructions end in RTI; go starts at 0");
   int Stores = 0;
   for (int i = 0; i < TS_OfsLoop; i++) if (Img[i] == 0x8D || Img[i] == 0x8E || Img[i] == 0x8C || Img[i] == 0x85) Stores++;
   Check(Stores == TS_StubCaptures, "the stub makes exactly the captures the freeze counts", std::to_string(Stores));
   Check(sizeof(TSSnapHeader) == 64 && TS_FileSize == 64 + 65536 + 1024 + sizeof(TSSnapIO), "the file layout adds up");
}

// Freeze the test program wherever the NMI lands: the frame and the captures must be what the CPU held when it took the interrupt
static void CheckFreezeEverywhere()
{
   int Bad = 0;
   std::string First;
   for (int Start = 0; Start < 80; Start++)
   {
      Machine M;
      LoadTestProgram(M);
      while (M.Cycles < Start) M.Step();
      if (!M.Freeze()) { Bad++; if (First.empty()) First = "start " + std::to_string(Start) + ": no freeze"; continue; }
      TSSnapHeader H = {};
      TS_HeaderFromFreeze(&H, &M.F);
      const bool Ok = M.Interrupts == 1 && H.PC == M.IntPC && H.A == M.IntA && H.X == M.IntX && H.Y == M.IntY &&
                      (uint8_t)(H.SP + 3) == M.IntS && H.P == (M.IntP & ~0x10) && H.DDR == 0x2F && H.Port == 0x37 &&
                      (M.Port & 0x07) == 0x04 && (M.DDR & 0x07) == 0x07 && M.Ultimax && !M.NMILine && !(H.Flags & tsfReentered) &&
                      M.DF3EWrites == 6;
      if (!Ok && First.empty())
         First = "start " + std::to_string(Start) + ": PC " + Hex(H.PC) + " vs " + Hex(M.IntPC) + ", A " + Hex(H.A, 2) + " vs " +
                 Hex(M.IntA, 2) + ", X " + Hex(H.X, 2) + " vs " + Hex(M.IntX, 2) + ", SP " + Hex(H.SP, 2) + "+3 vs " +
                 Hex(M.IntS, 2) + ", interrupts " + std::to_string(M.Interrupts);
      if (!Ok) Bad++;
   }
   Check(Bad == 0, "a freeze anywhere in a program with JSRs and INCs gives the interrupted PC, registers and stack", First);
}

// The program frozen, saved, then put back over another one (the loader): it must go on exactly where it was
static void CheckRestore()
{
   int Bad = 0;
   std::string First;
   for (int Start = 0; Start < 60; Start += 3)
   {
      Machine M;
      LoadTestProgram(M);
      while (M.Cycles < Start) M.Step();
      if (!M.Freeze()) { Bad++; continue; }
      TSSnapHeader H = {};
      TS_HeaderFromFreeze(&H, &M.F);
      uint8_t Snap[65536];
      memcpy(Snap, M.RAM, sizeof Snap);

      // the restore: the loader, SEI / JMP *, frozen the same way
      Machine R;
      R.Load(0x080D, { 0x78, 0x4C, 0x0E, 0x08 });
      R.PC = 0x080D;
      R.S = 0xFB;
      R.A = 0x99; R.X = 0x98; R.Y = 0x97;
      for (int i = 0; i < 5; i++) R.Step();
      if (!R.Freeze()) { Bad++; if (First.empty()) First = "the loader didn't freeze"; continue; }
      for (int i = 0; i < 10; i++) R.Step();   // spins
      memcpy(R.RAM, Snap, sizeof Snap);        // the DMA, with the CPU held
      TS_StubPatchFinal(R.Stub, &H);
      R.F.Phase = tspFinal;                    // TS_SetPhase, then go
      R.Stub[TS_OfsGo] = 1;
      for (int i = 0; i < 40 && !R.DoneSeen; i++) R.Step();
      R.Step();   // the first instruction of the restored program: its fetch tells when Ultimax went off

      // the original, resumed from the same frame by a plain RTI
      Machine O = M;
      O.Ultimax = false; O.Snooping = false;
      O.DDR = H.DDR; O.Port = H.Port; O.A = H.A; O.X = H.X; O.Y = H.Y; O.S = H.SP;
      O.RAM[0x0FF0] = 0x40; O.PC = 0x0FF0;     // RTI
      O.Step();
      O.Step();
      const bool Ok = R.DoneSeen && !R.Ultimax && R.GameOffBeforeFetchOf == H.PC && R.A == O.A && R.X == O.X && R.Y == O.Y &&
                      R.S == O.S && R.P == O.P && R.PC == O.PC && R.DDR == H.DDR && R.Port == H.Port &&
                      memcmp(R.RAM + 0x2000, O.RAM + 0x2000, 4) == 0;
      if (!Ok)
      {
         Bad++;
         if (First.empty())
            First = "start " + std::to_string(Start) + ": done " + std::to_string(R.DoneSeen) + ", Ultimax off before the fetch of " +
                    Hex(R.GameOffBeforeFetchOf & 0xFFFF) + " (PC " + Hex(H.PC) + "), PC " + Hex(R.PC) + " vs " + Hex(O.PC) +
                    ", A " + Hex(R.A, 2) + " vs " + Hex(O.A, 2) + ", S " + Hex(R.S, 2) + " vs " + Hex(O.S, 2) +
                    ", P " + Hex(R.P, 2) + " vs " + Hex(O.P, 2);
      }
   }
   Check(Bad == 0, "a restore over the loader resumes the program with its registers, flags and port, out of Ultimax", First);
}

// An IRQ takes the vector first (the NMI came too late for its sequence); the NMI is then taken after the stub's first store and
// runs a second sequence inside the stub
static void CheckReentry()
{
   Machine N;
   LoadTestProgram(N);
   for (int i = 0; i < 3; i++) N.Step();
   memset(&N.F, 0, sizeof N.F);
   N.Snooping = true;
   N.F.Phase = tspPushes;   // /NMI asserted, its edge not yet seen by the CPU
   N.IRQLine = true;
   N.Step();                // ends with the IRQ's sequence, whose vector the stub serves
   N.IRQLine = false;
   bool Fired = false;
   for (int i = 0; i < 60 && N.F.Phase != tspReady; i++)
   {
      if (!Fired && N.F.Phase == tspStub && N.F.NumCap == 1) { N.NMIPending = true; Fired = true; }
      N.Step();
   }
   TSSnapHeader H = {};
   TS_HeaderFromFreeze(&H, &N.F);
   Check(Fired && N.Interrupts == 2 && N.F.Phase == tspReady && (H.Flags & tsfReentered) && H.A == N.IntA && H.X == N.IntX &&
         H.Y == N.IntY && H.PC == N.IntPC && (uint8_t)(H.SP + 3) == N.IntS && (H.P & 0x04) == 0,
         "a second interrupt inside the stub starts the captures again and keeps the first frame",
         "phase " + std::to_string(N.F.Phase) + ", interrupts " + std::to_string(N.Interrupts) + ", A " + Hex(H.A, 2) + " vs " +
         Hex(N.IntA, 2) + ", SP " + Hex(H.SP, 2));
}

static void CheckShadow()
{
   TSShadow S;
   TS_ShadowDefaults(&S, false);
   Check(S.D011 == 0x9B && S.D012 == 0x37 && S.CIA[0].LatchA[0] == 0x25 && S.CIA[0].LatchA[1] == 0x40 && S.CIA[0].ICRMask == 1 &&
         S.CIA[1].ICRMask == 0 && S.CIA[1].LatchB[1] == 0xFF, "the defaults are what IOINIT leaves (PAL)");
   TS_ShadowDefaults(&S, true);
   Check(S.CIA[0].LatchA[0] == 0x95 && S.CIA[0].LatchA[1] == 0x42, "NTSC's jiffy latch");
   TS_ShadowWrite(&S, 0xD052, 0x80);   // $D012 through a mirror
   TS_ShadowWrite(&S, 0xD3D1, 0x1B);   // $D011
   TS_ShadowWrite(&S, 0xD7F8, 0x0F);   // SID $18
   TS_ShadowWrite(&S, 0xD41F, 0x55);   // SID $1F: not a writable register
   TS_ShadowWrite(&S, 0xDC14, 0x34);   // CIA1 latch A lo
   TS_ShadowWrite(&S, 0xDCF5, 0x12);   // and hi, through a mirror
   TS_ShadowWrite(&S, 0xDD0D, 0x82);   // CIA2: enable FLAG? no, timer B
   TS_ShadowWrite(&S, 0xDD0D, 0x90);   // and FLAG
   TS_ShadowWrite(&S, 0xDD0D, 0x02);   // then timer B off
   TS_ShadowWrite(&S, 0xDC0B, 0x91);   // TOD hours while CRB bit 7 is clear: the clock, not the alarm
   TS_ShadowWrite(&S, 0xDC0F, 0x80);
   TS_ShadowWrite(&S, 0xDC0B, 0x07);   // now the alarm
   TS_ShadowWrite(&S, 0xD800, 0x01);   // colour RAM
   Check(S.D012 == 0x80 && S.D011 == 0x1B && S.SID[0x18] == 0x0F && S.CIA[0].LatchA[0] == 0x34 && S.CIA[0].LatchA[1] == 0x12 &&
         S.CIA[1].ICRMask == 0x10 && S.CIA[0].Alarm[3] == 0x07 && S.CIA[0].CRB == 0x80,
         "writes through the mirrors, the interrupt mask's set and clear, and TOD alarm writes only with CRB bit 7");
}

struct Put { uint16_t A; uint8_t V; };
static void Collect(uint16_t A, uint8_t V, void *Ctx) { ((std::vector<Put>*)Ctx)->push_back({ A, V }); }

static void CheckIORestore()
{
   TSSnapIO IO;
   memset(&IO, 0, sizeof IO);
   TS_ShadowDefaults(&IO.Shadow, false);
   IO.VIC[0x11] = 0x9B;      // as read: bit 7 is the raster's bit 8
   IO.Shadow.D011 = 0x1B;    // as written: compare bit 8 clear
   IO.Shadow.D012 = 0xF8;
   IO.CIA[0][0x4] = 0x10; IO.CIA[0][0x5] = 0x20;   // counter A as read
   IO.CIA[0][0xB] = 0x12;    // 12 AM
   IO.CIA[0][0xE] = 0x11;    // started, force load seen
   IO.Shadow.CIA[0].ICRMask = 0x03;
   std::vector<Put> W;
   TS_IORestore(&IO, &Collect, &W);
   auto Find = [&](uint16_t A, int From = 0) { for (size_t i = From; i < W.size(); i++) if (W[i].A == A) return (int)i; return -1; };
   auto Last = [&](uint16_t A) { int r = -1; for (size_t i = 0; i < W.size(); i++) if (W[i].A == A) r = (int)i; return r; };
   bool Ok = W[Find(0xD011)].V == 0x1B && W[Find(0xD012)].V == 0xF8;
   Check(Ok, "the VIC gets the raster compare as written, not the raster as read");
   const int Stop = Find(0xDC0E), Load = Find(0xDC0E, Stop + 1), LatchLo = Find(0xDC04, Find(0xDC04) + 1);
   Ok = W[Stop].V == 0 && W[Find(0xDC04)].V == 0x10 && W[Load].V == 0x10 && Load < LatchLo && W[LatchLo].V == 0x25 &&
        W[Last(0xDC0E)].V == 0x01 && Last(0xDC0D) < Last(0xDC0E) && W[Last(0xDC0D)].V == 0x83;
   Check(Ok, "a timer is stopped, loaded with its count, given its latch, and started last, after the interrupt mask");
   const int Hours = Last(0xDC0B), Tenths = Last(0xDC08);
   Check(W[Hours].V == 0x92 && Hours < Tenths, "TOD gets 12 with AM/PM inverted, and hours before tenths");
   bool NoICRRead = true, NoCollision = true;
   for (const Put &p : W) { if (p.A == 0xD01E || p.A == 0xD01F) NoCollision = false; }
   Check(NoICRRead && NoCollision, "no write to the collision registers");
}

static void CheckStem()
{
   char Out[40];
   TS_FileStem(Out, "Quest for the King.prg", 24);
   Check(strcmp(Out, "Quest for the King") == 0, "a stem drops the extension", Out);
   TS_FileStem(Out, "a/b:c*d?  e", 24);
   Check(strcmp(Out, "abcd e") == 0, "and characters a FAT name can't hold", Out);
   TS_FileStem(Out, "", 24);
   Check(strcmp(Out, "Snapshot") == 0, "and names an unnamed one", Out);
   TS_FileStem(Out, "ABCDEFGHIJKLMNOPQRSTUVWXYZ", 24);
   Check(strlen(Out) == 24, "and keeps to the length", Out);
}

int main()
{
   CheckStubLayout();
   CheckFreezeEverywhere();
   CheckRestore();
   CheckReentry();
   CheckShadow();
   CheckIORestore();
   CheckStem();
   return Failures;
}
