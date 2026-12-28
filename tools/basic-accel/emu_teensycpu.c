// SPDX-License-Identifier: MIT
// emu_teensycpu: TeensyCPU (BasicAccel/TeensyCPU.h, which IOH_TeensyCPU.c runs on the TR+) on the
// host: BasicEmu.h boots the TDrive KERNAL, and TDrive's drive answers the mailbox from C. The rest of the C64 is EmuBench.h's model, at --speed native cycles per C64 cycle from reset;
// the KERNAL's PAL test answers PAL, as the firmware's does on a PAL machine (--no-pal-fix: the
// ROM's own test).
//
//   emu_teensycpu BASIC KERNAL CHARGEN PROGRAM.prg [--speed N] [--dma] [--no-pal-fix] [--put] [--reu KB] [--line TEXT]...
//
// PROGRAM.prg goes on a D64 held in memory as SINE, on device 8. At each READY. the next --line
// is typed (a CR is added; ten keys at most, the size of the keyboard buffer); the default lines
// are LOAD"SINE",8 and RUN. The run ends when the program writes 1 to $033C, as SinePlot.bas does.
// --reu gives TeensyCPU.h's REU KB kilobytes (a power of 2, 8 to 16384) of the host's memory, as a
// Multi IO set with the REU in it does on the TR+.
// --dma gives the drive a DMA host, which here writes the emulator's RAM directly. --put puts the
// program in memory at the first READY. instead (as the firmware hands over the one the TR menu
// launched), before the first line is typed.
//
// Prints the run as JSON: how it ended ("done"; "ready", every line typed and BASIC waiting for
// another; "menu", the KERNAL asked for the TR menu; "stopped" on a JAM, ANE or LXA;
// "time limit"), the screen, and what it took.
#define _POSIX_C_SOURCE 200809L  // clock_gettime under -std=c99
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EMU_BENCH_OWN_BUS
#include "../../Source/Teensy/BasicAccel/EmuBench.h"
#include "../../Source/Teensy/DiskImage/DiskImage.h"
#include "../../Source/Teensy/MinimalBoot/Common/tdrive/tdrive.c"
#include "../../Source/Teensy/MinimalBoot/Common/tdrive/tdrive_io.c"
#define PROGMEM
#include "../../Source/Teensy/MinimalBoot/Common/tdrive/td_kpatch.h"

#include "../../Source/Teensy/BasicAccel/TeensyCPU.h"

static vio_t V;
static vio_hot_t H;
static uint64_t CommandsBy[32], DmaBytes;

CPU6502_INLINE uint8_t BasicEmuBusRead(uint16_t Addr)
{
   uint8_t Value;
   return TeensyCPURead(Addr, &Value) ? Value : EmuBenchRead(Addr);
}

CPU6502_INLINE void BasicEmuBusWrite(uint16_t Addr, uint8_t Value)
{
   int Ours = TeensyCPUWrite(Addr, Value);
   if (Ours == 2) CommandsBy[Value & 31]++;
   else if (!Ours) EmuBenchWrite(Addr, Value);
}

CPU6502_INLINE bool Cpu6502IrqLine(void) { return EmuBenchIrqLine(); }
CPU6502_INLINE bool Cpu6502TakeNmi(void) { return false; }

static inline uint64_t EmuBenchNowNs(void)
{
   struct timespec T;
   clock_gettime(CLOCK_MONOTONIC, &T);
   return (uint64_t)T.tv_sec * 1000000000u + (uint64_t)T.tv_nsec;
}

static int DmaWrite(void *Ctx, uint16_t Addr, const uint8_t *Buf, uint16_t Len)
{
   DmaBytes += Len;
   return TeensyCPUDmaWrite(Ctx, Addr, Buf, Len);
}

// TD_KernalPatchApply (IOH_TDrive.c)
static bool PatchKernal(uint8_t *Img)
{
   for (const uint8_t *R = TD_KernalPatch;;)
   {
      uint16_t Addr = (uint16_t)(R[0] << 8 | R[1]), Len = (uint16_t)(R[2] << 8 | R[3]);
      if (!Len) return true;
      if (Addr < 0xe000 || Addr + Len > 0x10000) return false;
      memcpy(Img + (Addr - 0xe000), R + 4, Len);
      R += 4 + Len;
   }
}

static uint8_t *ReadFile(const char *Path, size_t Want, size_t *Got)
{
   FILE *F = fopen(Path, "rb");
   if (!F)
   {
      fprintf(stderr, "cannot open %s\n", Path);
      exit(2);
   }
   uint8_t *Data = calloc(1, 0x10000);
   size_t Len = fread(Data, 1, 0x10000, F);
   fclose(F);
   if (Want && Len != Want)
   {
      fprintf(stderr, "%s: %zu bytes, not %zu\n", Path, Len, Want);
      exit(2);
   }
   if (Got) *Got = Len;
   return Data;
}

static uint8_t Image[174848];
static d64_mem_t Mem;
static d64_t Disk;

static void MountWith(const uint8_t *Prg, size_t Len)
{
   d64_wfile_t Out;
   d64_mem_init(&Mem, Image, sizeof Image);
   if (d64_open_mem(&Disk, &Mem) || d64_format_blank(&Disk, "EMU", "TR") || d64_create(&Disk, "SINE", 2, 0, &Out) ||
       d64_write(&Disk, &Out, Prg, Len) != (int)Len || d64_close_write(&Disk, &Out))
   {
      fprintf(stderr, "cannot make the disk\n");
      exit(2);
   }
   vio_init(&V, &H);
   tdrive_attach(&V.vd, 0, &Disk, 1);
   tdrive_set_devices(&V.vd, 0, 0);  // automatic: device 8
   vio_publish_devices(&V);
}

// The screen's rows that are not blank, as a JSON array: screen codes to ASCII, '.' for graphics
static void PrintScreen(void)
{
   printf("[");
   for (int Row = 0, n = 0; Row < 25; Row++)
   {
      char Line[41];
      int End = 0;
      for (int Col = 0; Col < 40; Col++)
      {
         uint8_t C = BasicEmu.Ram[0x400 + Row * 40 + Col] & 0x7f;
         Line[Col] = (char)(C == 0 ? '@' : C < 27 ? 'A' + C - 1 : C < 32 ? '?' : C < 64 ? C : '.');
         if (C == '"' || C == '\\') Line[Col] = '\'';
         if (Line[Col] != ' ') End = Col + 1;
      }
      Line[End] = 0;
      if (End) printf("%s\"%s\"", n++ ? "," : "", Line);
   }
   printf("]");
}

int main(int argc, char **argv)
{
   double Speed = 20;
   bool Dma = false, PalFix = true, Put = false;
   unsigned ReuKB = 0;
   const char *Lines[16];
   int NLines = 0;
   if (argc < 5)
   {
      fprintf(stderr, "usage: emu_teensycpu BASIC KERNAL CHARGEN PROGRAM.prg [--speed N] [--dma] [--no-pal-fix] [--put] [--reu KB] [--line TEXT]...\n");
      return 2;
   }
   for (int i = 5; i < argc; i++)
   {
      if (!strcmp(argv[i], "--dma")) Dma = true;
      else if (!strcmp(argv[i], "--no-pal-fix")) PalFix = false;
      else if (!strcmp(argv[i], "--put")) Put = true;
      else if (i + 1 < argc && !strcmp(argv[i], "--speed")) Speed = atof(argv[++i]);
      else if (i + 1 < argc && !strcmp(argv[i], "--reu"))
      {
         ReuKB = (unsigned)atoi(argv[++i]);
         if (ReuKB < 8 || ReuKB > 16384 || (ReuKB & (ReuKB - 1)))
         {
            fprintf(stderr, "--reu takes a power of 2 from 8 to 16384\n");
            return 2;
         }
      }
      else if (i + 1 < argc && !strcmp(argv[i], "--line"))
      {
         if (NLines == 16 || strlen(argv[i + 1]) > 9)
         {
            fprintf(stderr, "at most 16 lines of 9 keys: the keyboard buffer holds 10, the CR included\n");
            return 2;
         }
         Lines[NLines++] = argv[++i];
      }
      else
      {
         fprintf(stderr, "bad option %s\n", argv[i]);
         return 2;
      }
   }
   if (!NLines)
   {
      Lines[NLines++] = "LOAD\"SINE\",8";
      Lines[NLines++] = "RUN";
   }
   uint8_t *Basic = ReadFile(argv[1], 0x2000, NULL), *Kernal = ReadFile(argv[2], 0x2000, NULL);
   uint8_t *Chargen = ReadFile(argv[3], 0x1000, NULL);
   size_t PrgLen;
   uint8_t *Prg = ReadFile(argv[4], 0, &PrgLen);
   if (!PatchKernal(Kernal))
   {
      fprintf(stderr, "a patch run leaves $E000-$FFFF\n");
      return 2;
   }
   MountWith(Prg, PrgLen);
   TeensyCPU.V = &V;
   const uint8_t Desc[TEENSY_CPU_DESC_REGS] = { 'T', 'R', 0x20, 0, 0, 0 };   // TDrive KERNAL alone, as IOS_DescFill gives it
   memcpy(TeensyCPU.Desc, Desc, sizeof Desc);
   static uint8_t DmaBuf[2048];
   if (Dma) vio_set_dma(&V, DmaWrite, TeensyCPUDmaRead, NULL, DmaBuf, sizeof DmaBuf);
   BasicEmuInit(NULL, Basic, Kernal, Chargen, (1u << BasicEmuHook_Count) - 1);
   if (PalFix && !TeensyCPUSetPal(BasicEmu.Kernal, true))
   {
      fprintf(stderr, "the KERNAL's PAL test is not where it was expected\n");
      return 2;
   }
   memset(&EmuBenchC64, 0, sizeof EmuBenchC64);
   EmuBenchC64.ReadCost = 3;
   EmuBenchC64.WriteCost = 1;

   if (ReuKB)
   {
      const uint32_t Pages = ReuKB / (TEENSY_CPU_REU_BANK / 1024);
      TeensyCPUReu.Pages = (uint8_t **)malloc(Pages * sizeof *TeensyCPUReu.Pages);
      for (uint32_t b = 0; b < Pages; b++) TeensyCPUReu.Pages[b] = (uint8_t *)calloc(1, TEENSY_CPU_REU_BANK);
      TeensyCPUReu.Size = ReuKB * 1024u;
   }

   Cpu6502 Cpu;
   TeensyCPUReset(&Cpu);
   double NextFrame = EMU_BENCH_PAL_FRAME, BootedAt = 0;
   int Typed = 0;
   const char *Why = NULL;
   clock_t Began = clock();
   while (!Why)
   {
      uint64_t Cycles = Cpu.Cycles;
      Cpu6502Stop Stop = BasicEmuRun(&Cpu, Cpu.Cycles + 64);
      EmuBenchAdvance((double)(uint32_t)(Cpu.Cycles - Cycles) / Speed);
      if (Stop == Cpu6502_Jam && Cpu.PC == TEENSY_CPU_MAIN)
      {
         if (!TeensyCPU.Booted) BootedAt = EmuBenchC64.Time;
         if (TeensyCPUWaiting())
         {
            if (Put)
            {
               Put = false;
               if (!TeensyCPUPutProgram(Prg + 2, (uint16_t)(PrgLen - 2)))
               {
                  fprintf(stderr, "the program does not fit below $A000\n");
                  return 2;
               }
            }
            if (Typed == NLines)
            {
               Why = "ready";
               break;
            }
            TeensyCPUType(Lines[Typed++]);
         }
         TeensyCPUStep(&Cpu);
         continue;
      }
      if (Stop != Cpu6502_Budget) Why = "stopped";
      else if (vio_take_menu(&V)) Why = "menu";
      else if (BasicEmu.Ram[EMU_BENCH_DONE] == 1) Why = "done";
      else if (EmuBenchC64.Time > 600e6) Why = "time limit";
      if (EmuBenchC64.Time >= NextFrame)
      {
         NextFrame += EMU_BENCH_PAL_FRAME;
         EmuBenchC64.Frames++;
         EmuBenchC64.Flushed += BasicEmuFlushVideo();
      }
   }
   double Host = (double)(clock() - Began) / CLOCKS_PER_SEC;
   printf("{\"end\":\"%s\",\"pc\":%u,\"typed\":%d,\"screen\":", Why, Cpu.PC, Typed);
   PrintScreen();
   printf(",\"speed\":%g,\"dma\":%s,\"bootCycles\":%.0f,\"runCycles\":%.0f,\"jiffies\":%u,", Speed, Dma ? "true" : "false",
          BootedAt, EmuBenchC64.Time - BootedAt, BasicEmu.Ram[830] | BasicEmu.Ram[831] << 8);
   printf("\"pal\":%u,\"commands\":%llu,\"commandsBy\":{", BasicEmu.Ram[0x2a6], (unsigned long long)TeensyCPU.Commands);
   for (int i = 0, n = 0; i < 32; i++)
      if (CommandsBy[i]) printf("%s\"%d\":%llu", n++ ? "," : "", i, (unsigned long long)CommandsBy[i]);
   printf("},\"dmaBytes\":%llu,\"busReads\":%llu,\"busWrites\":%llu,", (unsigned long long)DmaBytes,
          (unsigned long long)EmuBenchC64.Reads, (unsigned long long)EmuBenchC64.Writes);
   printf("\"reuTransfers\":%u,\"reuBytes\":%u,\"results\":[", TeensyCPUReu.Transfers, TeensyCPUReu.Bytes);
   for (int i = 0; i < 28; i++) printf("%s%u", i ? "," : "", BasicEmu.Ram[0x340 + i]);
   printf("],");
   printf("\"basicEnd\":%u,\"bitmap\":%u,\"hostSeconds\":%.3f}\n", BasicEmu.Ram[0x2d] | BasicEmu.Ram[0x2e] << 8,
          EmuBenchChecksum(0x2000, 0x3f3f), Host);
   return 0;
}
