// SPDX-License-Identifier: MIT
//
// Splits the emulator's time per 6502 instruction between dispatch and memory: each case runs
// one instruction 16 times over in a loop of 65536 rounds through Cpu6502Run and the BasicEmu
// bus, and the loop alone is timed too and taken off. A NOP is the opcode fetch and the dispatch;
// each other case adds its operand fetches and its data access to that. EmuMicroAccess times
// the bus's reads and writes alone, without the core.
//
// Included after EmuBench.h, whose BasicEmu state and clock it uses: the caller allocates both
// and calls BasicEmuInit first.
#ifndef EMU_MICRO_H
#define EMU_MICRO_H

#ifndef EMU_MICRO_CONST
#define EMU_MICRO_CONST
#endif

#define EMU_MICRO_AT     0x1000
#define EMU_MICRO_DATA   0x3000
#define EMU_MICRO_BODY   16
#define EMU_MICRO_ROUNDS 65536u

typedef struct {
   char Name[10];
   uint8_t Len, Op[3];
} EmuMicroCase;

static const EmuMicroCase EmuMicroCases[] EMU_MICRO_CONST = {
   { "loop", 0, { 0 } },
   { "NOP", 1, { 0xea } },
   { "LDA #", 2, { 0xa9, 0x01 } },
   { "LDA zp", 2, { 0xa5, 0x80 } },
   { "LDA abs", 3, { 0xad, EMU_MICRO_DATA & 0xff, EMU_MICRO_DATA >> 8 } },
   { "LDA (),Y", 2, { 0xb1, 0xfb } },
   { "STA zp", 2, { 0x85, 0x80 } },
   { "STA abs", 3, { 0x8d, EMU_MICRO_DATA & 0xff, EMU_MICRO_DATA >> 8 } },
   { "INC zp", 2, { 0xe6, 0x80 } },
   { "BNE", 2, { 0xd0, 0x00 } },  // taken, to the next instruction
};
#define EMU_MICRO_CASES (sizeof EmuMicroCases / sizeof EmuMicroCases[0])

typedef struct {
   uint64_t Ns[EMU_MICRO_CASES];            // the case's whole run, its loop included
   uint64_t Instructions[EMU_MICRO_CASES];
   uint64_t ReadNs, WriteNs;                // EMU_MICRO_ROUNDS * 16 of each
} EmuMicroResult;

//   LDX #0 / LDY #0 / SEI / Body x 16 / DEY / BNE Body / DEX / BNE Body / JAM
static EMU_BENCH_FN void EmuMicroBuild(const EmuMicroCase *C)
{
   uint8_t *P = &BasicEmu.Ram[EMU_MICRO_AT];
   *P++ = 0xa2; *P++ = 0x00;
   *P++ = 0xa0; *P++ = 0x00;
   *P++ = 0x78;
   uint8_t *Body = P;
   for (int i = 0; i < EMU_MICRO_BODY; i++)
      for (int b = 0; b < C->Len; b++) *P++ = C->Op[b];
   *P++ = 0x88;
   *P++ = 0xd0; *P = (uint8_t)(Body - (P + 1)); P++;
   *P++ = 0xca;
   *P++ = 0xd0; *P = (uint8_t)(Body - (P + 1)); P++;
   *P = 0x02;
#ifdef CPU6502_RUN_CACHE
   Cpu6502CacheFlush(&BasicEmu.Cache);
#endif
}

static EMU_BENCH_FN __attribute__((noinline)) bool EmuMicroCaseRun(const EmuMicroCase *C, uint64_t *Ns, uint64_t *Instructions)
{
   EmuMicroBuild(C);
   BasicEmu.Ram[0xfb] = EMU_MICRO_DATA & 0xff;
   BasicEmu.Ram[0xfc] = EMU_MICRO_DATA >> 8;
   Cpu6502 Cpu;
   memset(&Cpu, 0, sizeof Cpu);
   Cpu.PC = EMU_MICRO_AT;
   Cpu.S = 0xff;
   Cpu.P = CPU6502_U | CPU6502_I;
   Cpu6502Stop Stop;
   const uint64_t Began = EmuBenchNowNs();
   while ((Stop = Cpu6502Run(&Cpu, Cpu.Cycles + 0x10000000)) == Cpu6502_Budget) {}
   *Ns = EmuBenchNowNs() - Began;
   *Instructions = Cpu.Instructions;
   return Stop == Cpu6502_Jam && Cpu.PC == EMU_MICRO_AT + 5 + EMU_MICRO_BODY * C->Len + 6;
}

static EMU_BENCH_FN __attribute__((noinline)) void EmuMicroAccess(EmuMicroResult *R)
{
   const uint32_t N = EMU_MICRO_ROUNDS * EMU_MICRO_BODY;
   uint8_t Sum = 0;
   uint64_t Began = EmuBenchNowNs();
   for (uint32_t i = 0; i < N; i++) Sum += Cpu6502Read((uint16_t)(EMU_MICRO_DATA + (i & 0xff)));
   R->ReadNs = EmuBenchNowNs() - Began;
   Began = EmuBenchNowNs();
   for (uint32_t i = 0; i < N; i++) Cpu6502Write((uint16_t)(EMU_MICRO_DATA + (i & 0xff)), (uint8_t)(i + Sum));
   R->WriteNs = EmuBenchNowNs() - Began;
}

// false if a case did not stop where its program ends
static EMU_BENCH_FN __attribute__((unused)) bool EmuMicroRun(EmuMicroResult *R)
{
   memset(R, 0, sizeof *R);
   bool Ok = true;
   for (unsigned c = 0; c < EMU_MICRO_CASES; c++)
      Ok &= EmuMicroCaseRun(&EmuMicroCases[c], &R->Ns[c], &R->Instructions[c]);
   EmuMicroAccess(R);
   return Ok;
}

// A case's body instruction, the loop taken off, in hundredths of a nanosecond
CPU6502_INLINE uint64_t EmuMicroBodyCentiNs(const EmuMicroResult *R, unsigned Case)
{
   const uint64_t Loop = R->Ns[0], Ns = R->Ns[Case];
   return Ns > Loop ? (Ns - Loop) * 100 / (EMU_MICRO_ROUNDS * EMU_MICRO_BODY) : 0;
}

#endif
