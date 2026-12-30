// SPDX-License-Identifier: MIT
// KeyboardGrab.h on a C64 bus with CIA 1's ports, a keyboard, two joysticks and the raster register.
//   key C R 0|1    release or press the key in column C, row R
//   joy1|joy2 MASK lines pulled low, in hex
//   cia PRA DDRA DDRB   what the program left there, in hex
//   io N           I/O is banked out for the next N bus accesses, -1 for good
//   busy 0|1       another DMA user holds the bus
//   dead 0|1       PHI2 stopped
//   pause 0|1      the pause command
//   wait MS / peek (another command's read)
//   reset          what loop() does to the bus for doReset, with Teensy.ino's own ReleaseC64ForReset
//   grab / scan / end / state
#include <cstdint>
#include <cstdio>
#include <cstring>

#define FLASHMEM
#define PSTR(S) S
enum DMA_Trans_RnW { DMA_READ = true, DMA_WRITE = false };
enum DMA_Addr_Mode { DMA_ADDR_FIXED = true, DMA_ADDR_INCREMENT = false };
enum { DMA_S_DisableReady, DMA_S_ActiveReady, DMA_S_TransferReady, DMA_S_TransferExecuting, DMA_S_TransferComplete };

static uint8_t DMA_State, Keys[8], Joy1, Joy2, Ram[65536];
static uint8_t PRA = 0x7F, DDRA = 0xFF, DDRB;
static int IOOut, Starts;
static bool isFrozen, KeepC64Parked, Dead, DMALine;
static uint32_t Now, Cycle;

static uint32_t millis() { return Now; }
static void delay(uint32_t mS) { Now += mS; }
#define SetLEDOn (void)0
#define SetDMADeassert DMALine = false
#define Fab04_FullDMACapable

static uint8_t PinsA() { return (PRA | ~DDRA) & ~Joy2; }
static uint8_t PinsB()
{
   uint8_t Low = Joy1;
   for (int Col = 0; Col < 8; Col++) if (!(PinsA() >> Col & 1)) Low |= Keys[Col];
   return ~Low;   // the program's PRB is all ones
}

static bool HoldC64()
{
   if (Dead) return false;
   Starts++;
   DMALine = true;
   DMA_State = DMA_S_TransferReady;
   return true;
}

static bool PerformDMA(DMA_Trans_RnW RnW, uint16_t Addr, uint8_t *Buf, uint32_t Len, DMA_Addr_Mode Fixed)
{
   if (Dead) { DMALine = false; DMA_State = DMA_S_DisableReady; return false; }
   if (!KeepC64Parked || (DMA_State != DMA_S_TransferReady && DMA_State != DMA_S_TransferComplete)) Starts++;
   for (uint32_t i = 0; i < Len; i++, Cycle++)
   {
      const uint16_t A = Fixed ? Addr : Addr + i;
      uint8_t *Reg = A == 0xDC00 ? &PRA : A == 0xDC02 ? &DDRA : A == 0xDC03 ? &DDRB : NULL;
      if (IOOut) Reg = NULL;
      if (RnW) Buf[i] = IOOut ? Ram[A] : A == 0xD012 ? Cycle / 63 : A == 0xDC00 ? PinsA() : A == 0xDC01 ? PinsB() :
                        Reg ? *Reg : Ram[A];
      else *(Reg ? Reg : &Ram[A]) = Buf[i];
   }
   if (IOOut > 0) IOOut--;
   DMALine = true;
   DMA_State = DMA_S_TransferComplete;
   return true;
}

static bool CloseDMA()
{
   if (KeepC64Parked) return DMA_State == DMA_S_TransferComplete || DMA_State == DMA_S_TransferReady;
   DMALine = false;
   DMA_State = DMA_S_DisableReady;
   return !Dead;
}

#include "../KeyboardGrab.h"
#include "ReleaseC64ForReset.inc"   // cut from Teensy.ino by the test

int main()
{
   char Cmd[8];
   while (scanf("%7s", Cmd) == 1)
   {
      unsigned A, B, C;
      int N;
      if (!strcmp(Cmd, "key") && scanf("%u %u %u", &A, &B, &C) == 3) Keys[A] = (Keys[A] & ~(1 << B)) | C << B;
      else if (!strcmp(Cmd, "joy1") && scanf("%x", &A) == 1) Joy1 = A;
      else if (!strcmp(Cmd, "joy2") && scanf("%x", &A) == 1) Joy2 = A;
      else if (!strcmp(Cmd, "cia") && scanf("%x %x %x", &A, &B, &C) == 3) { PRA = A; DDRA = B; DDRB = C; }
      else if (!strcmp(Cmd, "io") && scanf("%d", &N) == 1) IOOut = N;
      else if (!strcmp(Cmd, "busy") && scanf("%u", &A) == 1) { DMALine = A; DMA_State = A ? DMA_S_ActiveReady : DMA_S_DisableReady; }
      else if (!strcmp(Cmd, "dead") && scanf("%u", &A) == 1) Dead = A;
      else if (!strcmp(Cmd, "wait") && scanf("%u", &A) == 1) { Now += A; KeyGrabCheckHost(); }
      else if (!strcmp(Cmd, "pause") && scanf("%u", &A) == 1)
      {  // as SerUSBIO.ino has it
         if (KeyGrabTakesPause(A)) continue;
         isFrozen = A;
         DMALine = A;
         DMA_State = A ? DMA_S_TransferReady : DMA_S_DisableReady;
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
         for (uint8_t V : Ram) Dirty += V != 0;
         printf("%s%s cia %02x %02x %02x ram %d starts %d\n", DMALine ? "parked" : "running",
                isFrozen ? " frozen" : "", PRA, DDRA, DDRB, Dirty, Starts);
      }
      else return 1;
   }
}
