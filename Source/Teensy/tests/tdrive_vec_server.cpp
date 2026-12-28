// SPDX-License-Identifier: MIT
// tdrive_vec_server: the TDrive register layer (MinimalBoot/Common/tdrive/tdrive_io.c) and the agent's vector engine (tdrive_vec.c),
//   both included, not copied, and built as C++ as the firmware builds them (they share static names). It serves one request at a
//   time so that tdrive-vec.test.js can play the agent against them, as the 6502 and the IO1/IO2 handlers would. Unit 0 holds a blank
//   D64 in memory, device 8.
// tdrive_vec_server REQUESTS REPLIES: one request per line from the named pipe REQUESTS, one reply line each to REPLIES. Numbers are
//   decimal, bytes hex.
//   reset                   a new register layer: unit 0 a blank D64 ("VVEC", "01") on device 8, unit 1 absent, no engines -> ok
//   usb PRESENT             unit 1 present (1) or not (0), with nothing mounted                                   -> ok
//   devices D0 D1           tdrive_set_devices, then vio_publish_devices                                          -> ok
//   armscan                 vio_arm_scan                                                                          -> N
//   engine BASE MACHINE     a vector engine (vvec_init; MACHINE 1: vvec_set_machine for a C128)                   -> its number
//   w OFF V                 a 6502 write to the mailbox register OFF (IO1)                                        -> ok
//   r OFF                   a 6502 read of it                                                                     -> V
//   win HEX                 the bytes into the IO2 window from its start                                          -> ok
//   send E CMD              CMD to the command register, then engine E's poll (the main loop); -> POLL STAT WINDOW (all 128 bytes)
//   quit
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../DiskImage/DiskImage.h"
#include "../MinimalBoot/Common/tdrive/tdrive.c"
#include "../MinimalBoot/Common/tdrive/tdrive_io.c"
#include "../MinimalBoot/Common/tdrive/tdrive_vec.c"

static uint8_t Image[174848];
static d64_mem_t Mem;
static d64_t Disk;
static vio_t V;
static vio_hot_t H;
#define MAXE 8
static vvec_t Engines[MAXE];
static int NEngines;

static int Reset(void)
{
   memset(Image, 0, sizeof Image);
   d64_mem_init(&Mem, Image, sizeof Image);
   if (d64_open_mem(&Disk, &Mem) || d64_format_blank(&Disk, "VVEC", "01")) return 1;
   vio_init(&V, &H);
   tdrive_attach(&V.vd, 0, &Disk, 1);
   tdrive_attach(&V.vd, 1, NULL, 0);
   tdrive_set_devices(&V.vd, 8, 0);
   vio_publish_devices(&V);
   NEngines = 0;
   return 0;
}

int main(int argc, char **argv)
{
   if (argc != 3) return 2;
   FILE *in = fopen(argv[1], "r"), *out = fopen(argv[2], "w");
   if (!in || !out || Reset()) return 2;
   static char line[4096];
   while (fgets(line, sizeof line, in)) {
      line[strcspn(line, "\r\n")] = 0;
      char *cmd = strtok(line, " ");
      if (!cmd || !strcmp(cmd, "quit")) break;
      char *a1 = strtok(NULL, " "), *a2 = strtok(NULL, " ");
      if (!strcmp(cmd, "reset")) fputs(Reset() ? "error" : "ok", out);
      else if (!strcmp(cmd, "usb") && a1) { tdrive_attach(&V.vd, 1, NULL, atoi(a1)); fputs("ok", out); }
      else if (!strcmp(cmd, "devices") && a2) {
         tdrive_set_devices(&V.vd, (uint8_t)atoi(a1), (uint8_t)atoi(a2));
         vio_publish_devices(&V);
         fputs("ok", out);
      } else if (!strcmp(cmd, "armscan")) fprintf(out, "%d", vio_arm_scan(&V));
      else if (!strcmp(cmd, "engine") && a2 && NEngines < MAXE) {
         vvec_init(&Engines[NEngines], &V, (uint16_t)atoi(a1));
         if (atoi(a2)) vvec_set_machine(&Engines[NEngines], (uint8_t)atoi(a2));
         fprintf(out, "%d", NEngines++);
      } else if (!strcmp(cmd, "w") && a2) { vio_io1_write(&H, (uint8_t)atoi(a1), (uint8_t)atoi(a2)); fputs("ok", out); }
      else if (!strcmp(cmd, "r") && a1) fprintf(out, "%d", vio_io1_read(&H, (uint8_t)atoi(a1)));
      else if (!strcmp(cmd, "win") && a1) {
         for (int i = 0; a1[2 * i] && a1[2 * i + 1]; i++) {
            unsigned v;
            sscanf(a1 + 2 * i, "%2x", &v);
            vio_io2_write(&H, (uint8_t)i, (uint8_t)v);
         }
         fputs("ok", out);
      } else if (!strcmp(cmd, "send") && a2 && atoi(a1) < NEngines) {
         vio_io1_write(&H, VIO_CMD, (uint8_t)atoi(a2));
         int polled = vvec_poll(&Engines[atoi(a1)]);
         fprintf(out, "%d %d ", polled, vio_io1_read(&H, VIO_STAT));
         for (int i = 0; i < VIO_WIN; i++) fprintf(out, "%02x", vio_io2_read(&H, (uint8_t)i));
      } else fputs("error", out);
      fputc('\n', out);
      fflush(out);
   }
   return 0;
}
