// SPDX-License-Identifier: MIT
// emu_micro: Source/Teensy/BasicAccel/EmuMicro.h on the host, which says what it times. Prints
// JSON: per case its name, its whole run's instructions and nanoseconds, and a body
// instruction's nanoseconds with the loop taken off; and the bus's reads and writes alone.
// The host's split between dispatch and memory is a guide to the Teensy's, not its speed: IOH_Debug
// prints the board's own after EmuBench's ITCM run.
#define _POSIX_C_SOURCE 200809L  // clock_gettime under -std=c99
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../../Source/Teensy/BasicAccel/EmuBench.h"
#include "../../Source/Teensy/BasicAccel/EmuMicro.h"

static inline uint64_t EmuBenchNowNs(void)
{
   struct timespec T;
   clock_gettime(CLOCK_MONOTONIC, &T);
   return (uint64_t)T.tv_sec * 1000000000u + (uint64_t)T.tv_nsec;
}

int main(void)
{
   static uint8_t Roms[0x4000];
   BasicEmuInit(NULL, Roms, Roms + 0x2000, NULL, 0);
   memset(&EmuBenchC64, 0, sizeof EmuBenchC64);
   EmuMicroResult R;
   const bool Ok = EmuMicroRun(&R);
   const double N = EMU_MICRO_ROUNDS * EMU_MICRO_BODY;
   printf("{\"ok\":%s,\"rounds\":%u,\"body\":%d,\"cases\":[", Ok ? "true" : "false", EMU_MICRO_ROUNDS, EMU_MICRO_BODY);
   for (unsigned c = 0; c < EMU_MICRO_CASES; c++)
      printf("%s{\"name\":\"%s\",\"instructions\":%llu,\"ns\":%llu,\"bodyNs\":%.2f}", c ? "," : "", EmuMicroCases[c].Name,
             (unsigned long long)R.Instructions[c], (unsigned long long)R.Ns[c], c ? EmuMicroBodyCentiNs(&R, c) / 100.0 : 0.0);
   printf("],\"readNs\":%.2f,\"writeNs\":%.2f}\n", R.ReadNs / N, R.WriteNs / N);
   return Ok ? 0 : 1;
}
