// SPDX-License-Identifier: MIT
// Runs BusStreamUSB.ino on a made-up USB port and clock, one command per stdin line:
//   cmd MODE NS    the command, sent by the USB host
//   pass uS        a pass of loop() this long after the last, with a ring that is always full
//   keep uS        the same from inside a command
//   host 0|1       the host stops or starts taking what is sent
//   state          whether the stream is on, packets sent
// A command prints what it answered.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define BusStreamHostTest
#define BusStreamBuild
#define FLASHMEM
#define FASTRUN
#define MASKEDRUN
#define PSTR(S) S
#define F_CPU_ACTUAL 816000000u
#define nSToCyc(N) ((N) * 816u / 1000)
#include "../BusStream.h"

enum : uint16_t { AckToken = 0x64CC, FailToken = 0x9B7F };
static const uint32_t Def_nS_MaxAdjNTSC = 993, nS_MaxAdj = 993;
static uint32_t Now, LastCycCnt, ARM_DWT_CYCCNT;
static bool HostReads = true;

static uint32_t micros() { return Now; }
static uint32_t millis() { return Now / 1000; }
static void yield() { Now += 100; }
static void __disable_irq() {}
static void __enable_irq() {}
static void delayMicroseconds(uint32_t uS)
{
   Now += uS;
   ARM_DWT_CYCCNT += uS * 816;
   LastCycCnt = (uint64_t)ARM_DWT_CYCCNT * 1022727 / 816000000 * 816000000 / 1022727;
}

struct Port
{
   int availableForWrite() { return HostReads ? 6144 : 0; }
   size_t write(const uint8_t *, size_t Size) { return Size; }
   void println(const char *Text) { printf("%s\n", Text); }
} Serial, *CmdChannel = &Serial;

static uint32_t Args[2], NextArg;
static bool GetUInt(uint32_t *Val, uint8_t) { *Val = Args[NextArg++]; return true; }
static void SendU16(uint16_t Val) { printf("%04x\n", Val); }
static void SendU32(uint32_t Val) { printf("%x\n", Val); }
static void FlushCmdChannel(Port *) {}
static void BusStreamArm();
#include "../BusStreamUSB.ino"

int main()
{
   char Line[80];
   while (fgets(Line, sizeof Line, stdin))
   {
      unsigned A = 0, B = 0;
      const bool Keep = sscanf(Line, "keep %u", &A) == 1;
      if (sscanf(Line, "cmd %u %u", &A, &B) == 2) { Args[0] = A; Args[1] = B; NextArg = 0; BusStreamCommand(); }
      else if (Keep || sscanf(Line, "pass %u", &A) == 1)
      {
         Now += A;
         BusStream.Head = BusStream.Tail + BusStream.Slots;
         if (Keep) BusStreamKeepUp();
         else if (BusStream.On) BusStreamService();
      }
      else if (sscanf(Line, "host %u", &A) == 1) HostReads = A;
      else if (!strncmp(Line, "state", 5)) printf("%s sent %u read %u\n", BusStream.On ? "on" : "off", BusStream.Tail, BusStreamReadnS);
      else return 2;
   }
   return 0;
}
