// SPDX-License-Identifier: MIT
// hook_equiv: BasicEmu.h's loop, MOVFM, MOVMF, PTRGET and CHRGET hooks against the C64's own ROM. Each case runs a
// random state through the ROM unhooked, then through the hook, and compares the registers, the
// cycle count and all 64K. Prints "ok NAME" or "FAIL NAME: case N, what differed"; the exit
// status is the number that failed.
//
//   hook_equiv BASIC KERNAL
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../Source/Teensy/BasicAccel/BasicEmu.h"

static inline uint8_t BasicEmuBusRead(uint16_t Addr) { return (uint8_t)(Addr >> 8); }
static inline void BasicEmuBusWrite(uint16_t Addr, uint8_t Value) { (void)Addr, (void)Value; }
static inline bool Cpu6502IrqLine(void) { return false; }
static inline bool Cpu6502TakeNmi(void) { return false; }

static uint8_t Basic[0x2000], Kernal[0x2000], Ram[0x10000], NativeRam[0x10000];
static uint32_t Seed = 0x2026c64;

static uint32_t Rand(void)
{
   Seed ^= Seed << 13;
   Seed ^= Seed >> 17;
   Seed ^= Seed << 5;
   return Seed;
}

static unsigned Below(unsigned N) { return Rand() % N; }

typedef struct {
   const char *Name;
   BasicEmuHookId Id;
   unsigned Cases, Answered;
   int Failed;
} Routine;

// Steps from Cpu until PC is one of Stops
static bool RunTo(Cpu6502 *Cpu, const uint16_t *Stops, unsigned N)
{
   for (unsigned Steps = 0; Steps < 2000000; Steps++)
   {
      for (unsigned i = 0; i < N; i++)
         if (Cpu->PC == Stops[i]) return true;
      Cpu6502Stop Stop = BasicEmuRun(Cpu, Cpu->Cycles + 1);
      if (Stop != Cpu6502_Budget) return false;
   }
   return false;
}

// Ram and Cpu through the ROM, then through the hooks; false and Why if they end differently
static bool Compare(Routine *R, Cpu6502 Cpu, const uint16_t *Stops, unsigned N, char *Why, size_t WhyLen)
{
   BasicEmuInit(Ram, Basic, Kernal, NULL, 0);
   Cpu6502 Native = Cpu;
   if (!RunTo(&Native, Stops, N))
   {
      snprintf(Why, WhyLen, "the ROM stopped at $%04x", Native.PC);
      return false;
   }
   memcpy(NativeRam, BasicEmu.Ram, sizeof NativeRam);

   BasicEmuInit(Ram, Basic, Kernal, NULL, (1u << BasicEmuHook_Count) - 1);
   Cpu6502 Hooked = Cpu;
   if (!RunTo(&Hooked, Stops, N))
   {
      snprintf(Why, WhyLen, "the hooked run stopped at $%04x", Hooked.PC);
      return false;
   }
   R->Answered += BasicEmu.HookCalls[R->Id] - BasicEmu.HookNative[R->Id];
   if (Native.PC != Hooked.PC || Native.A != Hooked.A || Native.X != Hooked.X || Native.Y != Hooked.Y || Native.S != Hooked.S ||
       Native.P != Hooked.P || Native.Cycles != Hooked.Cycles)
   {
      snprintf(Why, WhyLen, "PC A X Y S P cycles: ROM %04x %02x %02x %02x %02x %02x %llu, hook %04x %02x %02x %02x %02x %02x %llu",
               Native.PC, Native.A, Native.X, Native.Y, Native.S, Native.P, (unsigned long long)Native.Cycles, Hooked.PC,
               Hooked.A, Hooked.X, Hooked.Y, Hooked.S, Hooked.P, (unsigned long long)Hooked.Cycles);
      return false;
   }
   for (unsigned i = 0; i < 0x10000; i++)
      if (NativeRam[i] != BasicEmu.Ram[i])
      {
         snprintf(Why, WhyLen, "$%04x: ROM $%02x, hook $%02x", i, NativeRam[i], BasicEmu.Ram[i]);
         return false;
      }
   return true;
}

static void Fill(void)
{
   for (unsigned i = 0; i < sizeof Ram; i++) Ram[i] = (uint8_t)Rand();
   Ram[0] = 0x2f;
   Ram[1] = 0x37;
   memcpy(&Ram[0x73], &Kernal[0x3a2], 24);
}

// Registers at random, with decimal mode now and then; interrupts masked
static Cpu6502 RandomCpu(uint16_t PC)
{
   Cpu6502 Cpu = { PC, (uint8_t)Rand(), (uint8_t)Rand(), (uint8_t)Rand(), (uint8_t)(0x40 + Below(0xbf)), 0, 1000, 0 };
   Cpu.P = (uint8_t)((Rand() & (CPU6502_N | CPU6502_V | CPU6502_Z | CPU6502_C)) | CPU6502_U | CPU6502_I);
   if (!Below(16)) Cpu.P |= CPU6502_D;
   return Cpu;
}

// A name the search will compare often: a few first bytes, and the type in the high bits
static void Name(uint8_t *At)
{
   At[0] = (uint8_t)(0x41 + Below(4) + (Below(2) ? 0x80 : 0));
   At[1] = (uint8_t)(Below(3) ? 0 : 0x30 + Below(3)) | (Below(2) ? 0x80 : 0);
}

static void Target(uint16_t Table, unsigned Count, unsigned Size)
{
   if (Count && Below(3))
   {
      unsigned Pick = Below(Count) * Size;
      Ram[0x45] = Ram[(uint16_t)(Table + Pick)];
      Ram[0x46] = Ram[(uint16_t)(Table + Pick + 1)];
   }
   else Name(&Ram[0x45]);
}

static void Report(Routine *R)
{
   if (!R->Failed && !R->Answered) printf("FAIL %s: the hook answered none of %u cases\n", R->Name, R->Cases);
   else if (!R->Failed) printf("ok %s: %u cases, %u answered by the hook\n", R->Name, R->Cases, R->Answered);
}

static int Check(Routine *R, Cpu6502 Cpu, const uint16_t *Stops, unsigned N, unsigned Case)
{
   char Why[200];
   R->Cases++;
   if (Compare(R, Cpu, Stops, N, Why, sizeof Why)) return 0;
   if (R->Failed++ < 5) printf("FAIL %s: case %u, %s\n", R->Name, Case, Why);
   return 1;
}

static int VarSearch(void)
{
   Routine R = { "PTRGET's variable search", BasicEmuHook_VarSearch, 0, 0, 0 };
   static const uint16_t Stops[] = { 0xb11d, 0xb185, 0xb113 };
   for (unsigned Case = 0; Case < 3000; Case++)
   {
      Fill();
      unsigned Count = Below(4) ? Below(40) : 0;
      uint16_t Vartab = (uint16_t)(Case % 10 ? 0x0800 + Below(0x8000) : 0xffff - 7 * Count - Below(10));
      for (unsigned i = 0; i < Count; i++) Name(&Ram[(uint16_t)(Vartab + 7 * i)]);
      uint16_t Arytab = (uint16_t)(Vartab + 7 * Count);
      Ram[0x2d] = (uint8_t)Vartab, Ram[0x2e] = (uint8_t)(Vartab >> 8);
      Ram[0x2f] = (uint8_t)Arytab, Ram[0x30] = (uint8_t)(Arytab >> 8);
      Target(Vartab, Count, 7);
      Check(&R, RandomCpu(0xb0e7), Stops, 3, Case);
   }
   Report(&R);
   return R.Failed != 0;
}

// The search's memory of found variables, over a run of searches in one session with writes
// between them: each search's outputs against the same search with the memory emptied. The
// writes go through the 6502's own path: values, names (an earlier entry taking a remembered
// name), a new variable, the tables moved, and a bank switch.
static int VarRemembered(void)
{
   static BasicEmuState Before;
   const char *Title = "PTRGET's search, remembered";
   unsigned Searches = 0, Remembered = 0;
   int Failed = 0;
   for (unsigned Session = 0; Session < 40; Session++)
   {
      Fill();
      unsigned Count = 1 + Below(30);
      uint16_t Vartab = (uint16_t)(0x0801 + Below(0x7000));
      for (unsigned i = 0; i < Count; i++) Name(&Ram[(uint16_t)(Vartab + 7 * i)]);
      uint16_t Arytab = (uint16_t)(Vartab + 7 * Count);
      Ram[0x2d] = (uint8_t)Vartab, Ram[0x2e] = (uint8_t)(Vartab >> 8);
      Ram[0x2f] = (uint8_t)Arytab, Ram[0x30] = (uint8_t)(Arytab >> 8);
      BasicEmuInit(Ram, Basic, Kernal, NULL, (1u << BasicEmuHook_Count) - 1);
      for (unsigned Step = 0; Step < 400; Step++)
      {
         Vartab = (uint16_t)(BasicEmu.Ram[0x2d] | BasicEmu.Ram[0x2e] << 8);
         Count = (unsigned)((uint16_t)(BasicEmu.Ram[0x2f] | BasicEmu.Ram[0x30] << 8) - Vartab) / 7;
         const uint16_t Pick = (uint16_t)(Vartab + 7 * Below(Count ? Count : 1));
         switch (Below(30))
         {
            case 0: Cpu6502Write((uint16_t)(Pick + 2 + Below(5)), (uint8_t)Rand()); break;
            case 1: Cpu6502Write((uint16_t)(Pick + Below(2)), (uint8_t)Rand()); break;
            case 2:  // an entry takes the name of one after it
            {
               const uint16_t Later = (uint16_t)(Pick + 7 * Below(3));
               Cpu6502Write(Pick, BasicEmu.Ram[Later]);
               Cpu6502Write((uint16_t)(Pick + 1), BasicEmu.Ram[(uint16_t)(Later + 1)]);
               break;
            }
            case 3:  // a new variable at ARYTAB
            {
               const uint16_t At = (uint16_t)(Vartab + 7 * Count);
               Name(&BasicEmu.Ram[0x45]);
               Cpu6502Write(At, BasicEmu.Ram[0x45]);
               Cpu6502Write((uint16_t)(At + 1), BasicEmu.Ram[0x46]);
               Cpu6502Write(0x2f, (uint8_t)(At + 7));
               Cpu6502Write(0x30, (uint8_t)((At + 7) >> 8));
               break;
            }
            case 4:  // the table one entry shorter at the start
               if (Count > 1)
               {
                  Cpu6502Write(0x2d, (uint8_t)(Vartab + 7));
                  Cpu6502Write(0x2e, (uint8_t)((Vartab + 7) >> 8));
               }
               break;
            case 5: Cpu6502Write(1, Below(2) ? 0x36 : 0x37); break;
            default: break;
         }
         if (Below(3))
         {
            BasicEmu.Ram[0x45] = BasicEmu.Ram[Pick];
            BasicEmu.Ram[0x46] = BasicEmu.Ram[(uint16_t)(Pick + 1)];
         }
         else Name(&BasicEmu.Ram[0x45]);
         Cpu6502 Cpu = RandomCpu(0xb0e7);
         Cpu.P &= (uint8_t)~CPU6502_D;
         memcpy(&Before, &BasicEmu, sizeof Before);
         memset(BasicEmu.VarSlot, 0, sizeof BasicEmu.VarSlot);
         Cpu6502 Want = Cpu;
         const bool WantOk = BasicEmuVarSearch(&Want);
         uint8_t WantRam[0x10000];
         memcpy(WantRam, BasicEmu.Ram, sizeof WantRam);
         memcpy(&BasicEmu, &Before, sizeof Before);
         Cpu6502 Got = Cpu;
         const bool GotOk = BasicEmuVarSearch(&Got);
         Searches++;
         Remembered += BasicEmu.VarHits != Before.VarHits;
         if (WantOk != GotOk || memcmp(&Want, &Got, sizeof Want) || memcmp(WantRam, BasicEmu.Ram, sizeof WantRam))
         {
            if (Failed++ < 5)
               printf("FAIL %s: session %u step %u, PC A X Y P cycles: want %04x %02x %02x %02x %02x %llu, got %04x %02x %02x %02x %02x %llu\n",
                      Title, Session, Step, Want.PC, Want.A, Want.X, Want.Y, Want.P, (unsigned long long)Want.Cycles,
                      Got.PC, Got.A, Got.X, Got.Y, Got.P, (unsigned long long)Got.Cycles);
         }
      }
   }
   if (!Failed && !Remembered) printf("FAIL %s: nothing was remembered\n", Title), Failed = 1;
   else if (!Failed) printf("ok %s: %u searches, %u remembered\n", Title, Searches, Remembered);
   return Failed != 0;
}

static int AryScan(void)
{
   Routine R = { "the array search", BasicEmuHook_AryScan, 0, 0, 0 };
   static const uint16_t Stops[] = { 0xb261, 0xb24d, 0xb245 };
   for (unsigned Case = 0; Case < 3000; Case++)
   {
      Fill();
      unsigned Count = Below(4) ? Below(12) : 0;
      uint16_t Arytab = (uint16_t)(0x0800 + Below(0x6000)), At = Arytab, Starts[12];
      for (unsigned i = 0; i < Count; i++)
      {
         unsigned Len = Case % 50 == 0 && i == Count - 1 ? 0xff00 + Below(0x100) : 5 + Below(400);
         Starts[i] = At;
         Name(&Ram[At]);
         Ram[(uint16_t)(At + 2)] = (uint8_t)Len;
         Ram[(uint16_t)(At + 3)] = (uint8_t)(Len >> 8);
         At = (uint16_t)(At + Len);
      }
      Ram[0x2f] = (uint8_t)Arytab, Ram[0x30] = (uint8_t)(Arytab >> 8);
      Ram[0x31] = (uint8_t)At, Ram[0x32] = (uint8_t)(At >> 8);
      if (Count && Below(3))
      {
         uint16_t Pick = Starts[Below(Count)];
         Ram[0x45] = Ram[Pick], Ram[0x46] = Ram[(uint16_t)(Pick + 1)];
      }
      else Name(&Ram[0x45]);
      Check(&R, RandomCpu(0xb218), Stops, 3, Case);
   }
   Report(&R);
   return R.Failed != 0;
}

static int Umult(void)
{
   Routine R = { "the array index multiply", BasicEmuHook_Umult, 0, 0, 0 };
   static const uint16_t Stops[] = { 0x1003, 0xb30b };
   for (unsigned Case = 0; Case < 3000; Case++)
   {
      Fill();
      Ram[0x1000] = 0x20, Ram[0x1001] = 0x55, Ram[0x1002] = 0xb3;  // JSR $B355
      Cpu6502 Cpu = RandomCpu(0x1000);
      bool Small = Below(4);
      Ram[0x28] = (uint8_t)Rand();
      Cpu.A = Small ? 0 : (uint8_t)Rand();
      Ram[0x71] = (uint8_t)Rand();
      Ram[0x72] = Small ? (uint8_t)Below(2) : (uint8_t)Rand();
      Check(&R, Cpu, Stops, 2, Case);
   }
   Report(&R);
   return R.Failed != 0;
}

// A float's address: in a variable, in the zero page (FAC's own and MOVFM's $22/$23 among them), in the
// ROMs where no hook's JAM is, under I/O, or wrapping $FFFF
static uint16_t FloatAt(void)
{
   switch (Below(8))
   {
      case 0: return (uint16_t)(0x50 + Below(0x30));
      case 1: return (uint16_t)(0x1e + Below(8));
      case 2: return (uint16_t)(0xa000 + Below(0x80));
      case 3: return (uint16_t)(0xcffc + Below(0x1008));
      case 4: return (uint16_t)(0xfffb + Below(5));
      case 5: return (uint16_t)(0xe000 + Below(0x3c));
      default: return (uint16_t)(0x0800 + Below(0x8000));
   }
}

// FAC with the rounding byte's carry running into each of the mantissa's bytes, and out of all
static void Fac(void)
{
   if (Below(4)) Ram[0x61] = (uint8_t)(Below(8) ? 0x70 + Below(0x30) : Below(2) ? 0 : 0xff);
   for (unsigned i = 0x62; i <= 0x65; i++)
      if (Below(2)) Ram[i] = 0xff;
   if (Below(2)) Ram[0x70] |= 0x80;
   if (Ram[0x61] == 0xff && (Ram[0x70] & 0x80) && (Ram[0x62] & Ram[0x63] & Ram[0x64] & Ram[0x65]) == 0xff)
      Ram[0x61] = 0xfe;  // not ?OVERFLOW ERROR, which would not come back
}

static int MovFM(void)
{
   Routine R = { "MOVFM", BasicEmuHook_MovFM, 0, 0, 0 };
   static const uint16_t Stops[] = { 0x1003 };
   for (unsigned Case = 0; Case < 6000; Case++)
   {
      Fill();
      Ram[0x1000] = 0x20, Ram[0x1001] = 0xa2, Ram[0x1002] = 0xbb;  // JSR $BBA2
      Cpu6502 Cpu = RandomCpu(0x1000);
      uint16_t At = FloatAt();
      Cpu.A = (uint8_t)At, Cpu.Y = (uint8_t)(At >> 8);
      Check(&R, Cpu, Stops, 1, Case);
   }
   Report(&R);
   return R.Failed != 0;
}

// Five bytes stored at At would bank out the ROM ($00/$01), overwrite the pointer the stores go
// through ($22/$23), or the JSR or the return addresses on the stack, and the ROM would not come
// back to $1003. The hook declines the first two itself.
static bool Clobbers(uint16_t At, uint8_t S)
{
   for (unsigned i = 0; i < 5; i++)
   {
      const uint16_t A = (uint16_t)(At + i);
      if (A < 2 || A == 0x22 || A == 0x23 || (A >= 0x1000 && A < 0x1003) || (A >= 0x100 + S - 6 && A <= 0x100 + S)) return true;
   }
   return false;
}

static int MovMF(void)
{
   Routine R = { "MOVMF", BasicEmuHook_MovMF, 0, 0, 0 };
   static const uint16_t Stops[] = { 0x1003 };
   static const uint16_t Entries[] = { 0xbbd4, 0xbbd0, 0xbbc7, 0xbbca };
   for (unsigned Case = 0; Case < 8000; Case++)
   {
      Fill();
      Fac();
      uint16_t Entry = Entries[Case % 4];
      Ram[0x1000] = 0x20, Ram[0x1001] = (uint8_t)Entry, Ram[0x1002] = (uint8_t)(Entry >> 8);
      Cpu6502 Cpu = RandomCpu(0x1000);
      uint16_t At;
      do At = FloatAt();
      while (Clobbers(At, Cpu.S));
      Cpu.X = (uint8_t)At, Cpu.Y = (uint8_t)(At >> 8);
      Ram[0x49] = (uint8_t)At, Ram[0x4a] = (uint8_t)(At >> 8);
      Check(&R, Cpu, Stops, 1, Case);
   }
   Report(&R);
   return R.Failed != 0;
}

// Text at TXTPTR CHRGET treats each way: spaces, digits, a colon, letters, tokens and the end
static uint8_t TextByte(void)
{
   static const uint8_t Some[] = { 0x20, 0x20, 0x20, 0x30, 0x35, 0x39, 0x3a, 0x3b, 0x2f, 0x41, 0x5a, 0x80, 0xb2, 0xff, 0x00, 0x22 };
   return Below(4) ? Some[Below(sizeof Some)] : (uint8_t)Rand();
}

static int Chrget(void)
{
   Routine R = { "CHRGET at each call", BasicEmuHook_Chrget, 0, 0, 0 };
   for (unsigned Case = 0; Case < 6000; Case++)
   {
      Fill();
      unsigned Site = Case % BASIC_EMU_CHRGET_SITES;
      bool Jmp = Site >= BASIC_EMU_CHRGET_SITES - BASIC_EMU_CHRGET_JMPS;
      uint16_t Ptr = (uint16_t)(Case % 7 == 0 ? 0x08fc + Below(4) + 0x100 * Below(0x80) : 0x0800 + Below(0x7000));
      Ram[0x7a] = (uint8_t)Ptr, Ram[0x7b] = (uint8_t)(Ptr >> 8);
      for (unsigned i = 0; i < 12; i++) Ram[(uint16_t)(Ptr + i)] = TextByte();
      if (Case % 97 == 0) Ram[Below(2) ? 0x7d : 0x81]++;  // a program's own CHRGET, stopping elsewhere: the hook declines it
      Cpu6502 Cpu = RandomCpu(BasicEmuChrgetSites[Site]);
      uint16_t Stop = (uint16_t)(Cpu.PC + 3);
      if (Jmp)
      {
         Ram[0x100 | Cpu.S] = 0x0f;
         Ram[0x100 | (uint8_t)(Cpu.S - 1)] = 0xff;
         Cpu.S -= 2;
         Stop = 0x1000;
      }
      Check(&R, Cpu, &Stop, 1, Case);
   }
   Report(&R);
   return R.Failed != 0;
}

// A name at TXTPTR as PTRGET meets it: a letter (now and then not, a syntax error), letters and
// digits with spaces between, then $, %, ( or other text; in the variable table or not
static int PtrGet(void)
{
   Routine R = { "PTRGET", BasicEmuHook_PtrGet, 0, 0, 0 };
   static const uint16_t Stops[] = { 0x1000, 0xb11d, 0xb1d1, 0xaf08 };
   static const uint8_t Alnum[] = "ABCZ0129";
   for (unsigned Case = 0; Case < 8000; Case++)
   {
      Fill();
      uint16_t Ptr = (uint16_t)(Case % 11 == 0 ? 0x08fc + Below(4) + 0x100 * Below(0x80) : Case % 53 == 0 ? 0xcffc + Below(4) : 0x0800 + Below(0x7000));
      Ram[0x7a] = (uint8_t)Ptr, Ram[0x7b] = (uint8_t)(Ptr >> 8);
      uint8_t Text[16];
      unsigned Len = 0;
      Text[Len++] = Below(20) ? (uint8_t)(0x41 + Below(26)) : TextByte();
      for (unsigned i = Below(4); i; i--)
      {
         if (!Below(4)) Text[Len++] = 0x20;
         Text[Len++] = Alnum[Below(sizeof Alnum - 1)];
      }
      if (!Below(5)) Text[Len++] = 0x20;
      static const uint8_t After[] = { 0x24, 0x25, 0x28, 0x3a, 0x00, 0xb2, 0x2c };
      Text[Len++] = Below(4) ? After[Below(sizeof After)] : TextByte();
      if (!Below(3)) Text[Len++] = 0x28;
      while (Len < sizeof Text) Text[Len++] = TextByte();
      for (unsigned i = 0; i < Len; i++) Ram[(uint16_t)(Ptr + i)] = Text[i];
      Ram[0x10] = Below(6) ? 0 : (uint8_t)Rand();

      // the name as PTRGET encodes it, to put in the table
      uint8_t Key[2] = { Text[0], 0 };
      unsigned At = 1;
      while (At < Len && Text[At] == 0x20) At++;
      bool Second = false;
      while (At < Len && ((Text[At] >= 0x30 && Text[At] <= 0x39) || (Text[At] >= 0x41 && Text[At] <= 0x5a) || Text[At] == 0x20))
      {
         if (Text[At] != 0x20 && !Second) Key[1] = Text[At], Second = true;
         At++;
      }
      if (At < Len && Text[At] == 0x24) Key[1] |= 0x80;
      if (At < Len && Text[At] == 0x25) Key[0] |= 0x80, Key[1] |= 0x80;

      unsigned Count = Below(4) ? Below(30) : 0;
      uint16_t Vartab = (uint16_t)(0x0800 + Below(0x8000));
      for (unsigned i = 0; i < Count; i++) Name(&Ram[(uint16_t)(Vartab + 7 * i)]);
      if (Count && Below(2))
      {
         uint16_t Pick = (uint16_t)(Vartab + 7 * Below(Count));
         Ram[Pick] = Key[0], Ram[(uint16_t)(Pick + 1)] = Key[1];
      }
      uint16_t Arytab = (uint16_t)(Vartab + 7 * Count);
      Ram[0x2d] = (uint8_t)Vartab, Ram[0x2e] = (uint8_t)(Vartab >> 8);
      Ram[0x2f] = (uint8_t)Arytab, Ram[0x30] = (uint8_t)(Arytab >> 8);
      if (Case % 97 == 0) Ram[Below(2) ? 0x7d : 0x81]++;  // a program's own CHRGET: the hook declines it

      Cpu6502 Cpu = RandomCpu(0xb08b);
      Ram[0x100 | Cpu.S] = 0x0f;  // as a JSR from $0FFD left it
      Ram[0x100 | (uint8_t)(Cpu.S - 1)] = 0xff;
      Cpu.S -= 2;
      Check(&R, Cpu, Stops, 4, Case);
   }
   Report(&R);
   return R.Failed != 0;
}

static void ReadRom(const char *Path, uint8_t *Out, size_t Len)
{
   FILE *F = fopen(Path, "rb");
   if (!F || fread(Out, 1, Len, F) != Len)
   {
      fprintf(stderr, "cannot read %zu bytes from %s\n", Len, Path);
      exit(2);
   }
   fclose(F);
}

int main(int argc, char **argv)
{
   if (argc != 3)
   {
      fprintf(stderr, "usage: hook_equiv BASIC KERNAL\n");
      return 2;
   }
   ReadRom(argv[1], Basic, sizeof Basic);
   ReadRom(argv[2], Kernal, sizeof Kernal);
   for (unsigned i = 0; i < BASIC_EMU_CHRGET_SITES; i++)
   {
      const uint8_t *At = &Basic[BasicEmuChrgetSites[i] - 0xa000];
      bool Jmp = i >= BASIC_EMU_CHRGET_SITES - BASIC_EMU_CHRGET_JMPS;
      if (At[0] != (Jmp ? 0x4c : 0x20) || (At[1] != 0x73 && At[1] != 0x79) || At[2])
      {
         printf("FAIL CHRGET site $%04x is not a %s to CHRGET in this ROM\n", BasicEmuChrgetSites[i], Jmp ? "JMP" : "JSR");
         return 1;
      }
   }
   return VarSearch() + VarRemembered() + AryScan() + Umult() + MovFM() + MovMF() + PtrGet() + Chrget();
}
