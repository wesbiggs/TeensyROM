// SPDX-License-Identifier: MIT
// emu_tdrive: BasicEmu.h booting the TDrive KERNAL, with TDrive's drive answering the mailbox from
// C. It is the model of the boot-to-emulation mode: the KERNAL's mailbox accesses never cross the
// bus, and a command is answered before the KERNAL reads STAT, so a LOAD never hands the bus to
// the 6510. The rest of the C64 is EmuBench.h's model.
//
//   emu_tdrive BASIC KERNAL CHARGEN PROGRAM.prg [--speed N] [--dma] [--line TEXT]...
//
// PROGRAM.prg goes on a D64 held in memory as SINE, on device 8. At each READY. the next --line
// is typed (a CR is added; ten keys at most, the size of the keyboard buffer); the default lines
// are LOAD"SINE",8 and RUN. The run ends when the program writes 1 to $033C, as SinePlot.bas does.
// --dma gives the drive a DMA host, which here writes the emulator's RAM directly.
//
// Prints the run as JSON: how it ended ("done"; "ready", every line typed and BASIC waiting for
// another; "menu", the KERNAL asked for the TR menu; "stopped" on a JAM or undocumented opcode;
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

#define MBOX 0xde10  // TD_MboxBase in IOH_TDrive.c
#define WINDOW (0xdf00 + VIO_WIN_OFS)
#define MAIN 0xa480  // BASIC's main loop, where it asks for a line

static vio_t V;
static vio_hot_t H;
static bool Booted;
static uint64_t Commands, CommandsBy[32];

// The patched KERNAL's cold start sends VIO_MENU (back to the TR menu) once it reads both ID
// registers, so ID1 reads as the floating bus until BASIC is up: then a SYS 64738 leaves, as
// under the TDrive handler. ID0 alone is the KERNAL's test that the drive is there.
static uint8_t MailboxRead(uint8_t Off)
{
   if (Off == VIO_ID1 && !Booted) return 0xde;
   return vio_io1_read(&H, Off);
}

static void MailboxWrite(uint8_t Off, uint8_t Value)
{
   vio_io1_write(&H, Off, Value);
   if (Off != VIO_CMD) return;
   Commands++;
   CommandsBy[Value & 31]++;
   vio_poll(&V);
}

CPU6502_INLINE uint8_t BasicEmuBusRead(uint16_t Addr)
{
   if (Addr >= MBOX && Addr < MBOX + VIO_NREGS) return MailboxRead((uint8_t)(Addr - MBOX));
   if (Addr >= WINDOW) return vio_io2_read(&H, (uint8_t)(Addr - WINDOW));
   if (Addr >= 0xde00) return 0xde;  // nothing else answers IO1 or IO2
   return EmuBenchRead(Addr);
}

CPU6502_INLINE void BasicEmuBusWrite(uint16_t Addr, uint8_t Value)
{
   if (Addr >= MBOX && Addr < MBOX + VIO_NREGS) MailboxWrite((uint8_t)(Addr - MBOX), Value);
   else if (Addr >= WINDOW) vio_io2_write(&H, (uint8_t)(Addr - WINDOW), Value);
   else if (Addr < 0xde00) EmuBenchWrite(Addr, Value);
}

static inline uint64_t EmuBenchNowNs(void)
{
   struct timespec T;
   clock_gettime(CLOCK_MONOTONIC, &T);
   return (uint64_t)T.tv_sec * 1000000000u + (uint64_t)T.tv_nsec;
}

// The drive's DMA host: on the board the C64's RAM is the emulator's copy too
static uint64_t DmaBytes;
static int DmaWrite(void *Ctx, uint16_t Addr, const uint8_t *Buf, uint16_t Len)
{
   (void)Ctx;
   for (uint32_t i = 0; i < Len; i++)
   {
      BasicEmu.Ram[(uint16_t)(Addr + i)] = Buf[i];
      BasicEmuMarkDirty((uint16_t)(Addr + i));
   }
   DmaBytes += Len;
   return 1;
}
static int DmaRead(void *Ctx, uint16_t Addr, uint8_t *Buf, uint16_t Len)
{
   (void)Ctx;
   for (uint32_t i = 0; i < Len; i++) Buf[i] = BasicEmu.Ram[(uint16_t)(Addr + i)];
   return 1;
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
   bool Dma = false;
   const char *Lines[16];
   int NLines = 0;
   if (argc < 5)
   {
      fprintf(stderr, "usage: emu_tdrive BASIC KERNAL CHARGEN PROGRAM.prg [--speed N] [--dma] [--line TEXT]...\n");
      return 2;
   }
   for (int i = 5; i < argc; i++)
   {
      if (!strcmp(argv[i], "--dma")) Dma = true;
      else if (i + 1 < argc && !strcmp(argv[i], "--speed")) Speed = atof(argv[++i]);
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
   static uint8_t DmaBuf[2048];
   if (Dma) vio_set_dma(&V, DmaWrite, DmaRead, NULL, DmaBuf, sizeof DmaBuf);
   BasicEmuInit(NULL, Basic, Kernal, Chargen, (1u << BasicEmuHook_Count) - 1);
   memset(&EmuBenchC64, 0, sizeof EmuBenchC64);
   EmuBenchC64.ReadCost = 3;
   EmuBenchC64.WriteCost = 1;

   uint8_t MainByte = BasicEmu.Basic[MAIN - 0xa000];
   BasicEmu.Basic[MAIN - 0xa000] = 0x02;
   Cpu6502 Cpu;
   memset(&Cpu, 0, sizeof Cpu);
   Cpu6502Reset(&Cpu);
   double NextFrame = EMU_BENCH_PAL_FRAME, BootedAt = 0;
   int Typed = 0;
   const char *Why = NULL;
   clock_t Began = clock();
   while (!Why)
   {
      uint64_t Cycles = Cpu.Cycles;
      Cpu6502Stop Stop = BasicEmuRun(&Cpu, Cpu.Cycles + 64);
      // boot at the C64's speed: faster, the KERNAL's PAL check finds NTSC (EmuBench.h)
      EmuBenchAdvance((double)(uint32_t)(Cpu.Cycles - Cycles) / (Booted ? Speed : 1));
      if (Stop == Cpu6502_Jam && Cpu.PC == MAIN)
      {
         if (!Booted)
         {
            Booted = true;
            BootedAt = EmuBenchC64.Time;
         }
         // a line typed and not yet taken: an IRQ came between the trap and the instruction
         if (BasicEmu.Ram[0xc6] == 0)
         {
            if (Typed == NLines)
            {
               Why = "ready";
               break;
            }
            size_t Len = strlen(Lines[Typed]);
            memcpy(&BasicEmu.Ram[0x277], Lines[Typed++], Len);
            BasicEmu.Ram[0x277 + Len] = '\r';
            BasicEmu.Ram[0xc6] = (uint8_t)(Len + 1);
         }
         BasicEmu.Basic[MAIN - 0xa000] = MainByte;
         BasicEmuRun(&Cpu, Cpu.Cycles + 1);
         BasicEmu.Basic[MAIN - 0xa000] = 0x02;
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
   printf("\"commands\":%llu,\"commandsBy\":{", (unsigned long long)Commands);
   for (int i = 0, n = 0; i < 32; i++)
      if (CommandsBy[i]) printf("%s\"%d\":%llu", n++ ? "," : "", i, (unsigned long long)CommandsBy[i]);
   printf("},\"dmaBytes\":%llu,\"busReads\":%llu,\"busWrites\":%llu,", (unsigned long long)DmaBytes,
          (unsigned long long)EmuBenchC64.Reads, (unsigned long long)EmuBenchC64.Writes);
   printf("\"basicEnd\":%u,\"bitmap\":%u,\"hostSeconds\":%.3f}\n", BasicEmu.Ram[0x2d] | BasicEmu.Ram[0x2e] << 8,
          EmuBenchChecksum(0x2000, 0x3f3f), Host);
   return 0;
}
