// SPDX-License-Identifier: MIT
// tdrive_bus_server: the TDrive engine (MinimalBoot/Common/tdrive/tdrive.c, included, not copied) on two units, served one request
//   at a time so that a C64 program run on the host 6502 (tools/c64/kernal-sim.mjs) can talk to it the way the KERNAL's serial
//   routines do. Used by tools/c64/tdcopy-run.test.mjs, and its one-shot image commands (below) by tdrive-glue.test.js.
// tdrive_bus_server REQUESTS REPLIES CARD: reads one request per line from the named pipe REQUESTS and writes one line per request to
//   REPLIES. CARD is a folder that plays the SD card behind unit 1: CD: mounts an image from it (names in lower case), N: creates one,
//   and "!STATE" gives the TR menu's colour line set with `colours`. Unit 0 holds an image loaded with `attach` (the "real" drive).
// Requests (numbers decimal, bytes as hex, "-" for none):
//   devices D0 D1            the device numbers of units 0 and 1                       -> ok
//   attach U PATH|-          load PATH into memory as unit U's image (- = none)          -> ok | error
//   colours TEXT|-           the third line of "!STATE"                                  -> ok
//   listen DEV SA HEX|-      LISTEN, SECOND SA, the bytes, UNLSN                         -> ST
//   get DEV SA               TALK, TKSA SA, one ACPTR, UNTLK                             -> BYTE ST (BYTE -1: nothing came)
//   talk DEV SA              TALK, TKSA SA, ACPTRs up to EOI, UNTLK                      -> HEX ST
//   dumpunit U PATH          write unit U's image (as it is in memory) to PATH           -> ok | error
//   dumpcard NAME PATH       the card's NAME as the drive sees it: the copy mounted in memory if it was mounted, else the file
//   readfile U NAME          NAME from unit U's image                                    -> HEX | none
//   mkimg PATH SIZE NAME ID [FILE HEX]...  a blank image of SIZE bytes (174848 d64, 349696 d71) with these PRG files -> ok | error
//   quit
// tdrive_bus_server mkimg PATH SIZE NAME ID [FILE HEX]...   the mkimg request, once, for a test that only needs images (no pipes)
// tdrive_bus_server list PATH         the image's header, then a line per file ("NAME" TYPE BLOCKS), then BLOCKS free (the tree's own reader,
//                                     in place of c1541 -list)
// tdrive_bus_server read PATH NAME    the file's bytes as hex, or none
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "../DiskImage/DiskImage.h"
#include "../MinimalBoot/Common/tdrive/tdrive.c"

typedef struct {
   uint8_t *data;
   size_t len;
   d64_mem_t mem;
   d64_t disk;
   char name[64];   // the card name it came from ("" for an attached image)
} Image;

#define MAXIMG 16
static Image *Images[MAXIMG];
static int NImages;
static tdrive_t Drive;
static td_host_t Host;
static const char *Card;
static char Colours[32];
static uint8_t State[64];
static int StateLen, StatePos;

static Image *Load(const char *path, const char *name)
{
   FILE *f = fopen(path, "rb");
   if (!f) return NULL;
   fseek(f, 0, SEEK_END);
   long n = ftell(f);
   fseek(f, 0, SEEK_SET);
   Image *im = calloc(1, sizeof *im);
   im->data = malloc((size_t)n);
   im->len = (size_t)n;
   if (fread(im->data, 1, im->len, f) != im->len) { fclose(f); return NULL; }
   fclose(f);
   d64_mem_init(&im->mem, im->data, im->len);
   if (d64_open_mem(&im->disk, &im->mem)) return NULL;
   snprintf(im->name, sizeof im->name, "%s", name);
   if (NImages < MAXIMG) Images[NImages++] = im;
   return im;
}

static void CardPath(char *out, size_t cap, const char *name)
{
   size_t n = (size_t)snprintf(out, cap, "%s/", Card);
   for (; *name && n + 1 < cap; name++) out[n++] = (char)tolower((unsigned char)*name);
   out[n] = 0;
}

static Image *Mounted(const char *name)   // the newest copy of the card's NAME in memory
{
   for (int i = NImages - 1; i >= 0; i--) if (!strcmp(Images[i]->name, name)) return Images[i];
   return NULL;
}

// ---- the card, as the Teensy's glue serves it ----
static int HostMount(void *ctx, int unit, const char *name, d64_t **out)
{
   (void)ctx; (void)unit;
   char path[512], low[64];
   CardPath(path, sizeof path, name);
   snprintf(low, sizeof low, "%s", path + strlen(Card) + 1);
   FILE *f = fopen(path, "rb");
   if (!f) return 62;
   fclose(f);
   Image *im = Load(path, low);
   if (!im) return 62;
   *out = &im->disk;
   return 0;
}

static int HostCreate(void *ctx, int unit, const char *name, uint32_t size, d64_t **out)
{
   char path[512];
   CardPath(path, sizeof path, name);
   FILE *f = fopen(path, "rb");
   if (f) { fclose(f); return 63; }
   f = fopen(path, "wb");
   if (!f) return 26;
   for (uint32_t i = 0; i < size; i++) fputc(0, f);
   fclose(f);
   return HostMount(ctx, unit, name, out);
}

static void HostUnmount(void *ctx, int unit) { (void)ctx; (void)unit; }

static int HostChdir(void *ctx, int unit, const char *name)   // only the card's root
{
   (void)ctx; (void)unit;
   return !strcmp(name, "/") || !strcmp(name, "..") ? 0 : 62;
}

static int HostHfOpen(void *ctx, int unit, int kind, int write)
{
   (void)ctx; (void)unit; (void)write;
   if (kind != TD_HF_STATE) return 62;
   StateLen = snprintf((char *)State, sizeof State, "\r/\r%s%s", Colours, Colours[0] ? "\r" : "");
   StatePos = 0;
   return 0;
}

static int HostHfRead(void *ctx, int unit, uint8_t *buf, int n)
{
   (void)ctx; (void)unit;
   int k = StateLen - StatePos < n ? StateLen - StatePos : n;
   memcpy(buf, State + StatePos, (size_t)k);
   StatePos += k;
   return k;
}

static void HostHfClose(void *ctx, int unit, int write) { (void)ctx; (void)unit; (void)write; }

// ---- the bus ----
static uint8_t Box(uint8_t cmd, uint8_t arg, uint8_t *data)
{
   uint8_t d = 0, st = 0;
   tdrive_mailbox(&Drive, cmd, arg, &d, &st);
   if (data) *data = d;
   return st;
}

static int Hex(const char *s, uint8_t *out, int cap)
{
   int n = 0;
   if (!strcmp(s, "-")) return 0;
   for (; s[0] && s[1] && n < cap; s += 2) {
      unsigned v;
      sscanf(s, "%2x", &v);
      out[n++] = (uint8_t)v;
   }
   return n;
}

static void PutHex(FILE *out, const uint8_t *b, size_t n)
{
   if (!n) fputc('-', out);
   for (size_t i = 0; i < n; i++) fprintf(out, "%02x", b[i]);
}

static int Write(const char *path, const uint8_t *b, size_t n)
{
   FILE *f = fopen(path, "wb");
   if (!f) return 1;
   size_t w = fwrite(b, 1, n, f);
   return fclose(f) || w != n;
}

static int MkImg(char *args)
{
   char *path = strtok(args, " "), *size = strtok(NULL, " "), *name = strtok(NULL, " "), *id = strtok(NULL, " ");
   if (!path || !size || !name || !id) return 1;
   size_t len = (size_t)atol(size);
   uint8_t *data = calloc(1, len);
   d64_mem_t mem;
   d64_t disk;
   for (char *p = name; *p; p++) if (*p == '_') *p = ' ';
   d64_mem_init(&mem, data, len);
   if (d64_open_mem(&disk, &mem) || d64_format_blank(&disk, name, id)) return 1;
   for (char *fn; (fn = strtok(NULL, " ")) != NULL;) {
      char *hex = strtok(NULL, " ");
      if (!hex) return 1;
      size_t n = strlen(hex) / 2;
      uint8_t *b = malloc(n + 1);
      Hex(hex, b, (int)n);
      d64_wfile_t w;
      if (d64_create(&disk, fn, 2, 0, &w) || d64_write(&disk, &w, b, n) != (int)n || d64_close_write(&disk, &w)) return 1;
      free(b);
   }
   int r = Write(path, data, len);
   free(data);
   return r;
}

static Image *Open(const char *path)
{
   return Load(path, "");
}

static int OneShot(int argc, char **argv)
{
   static char args[1 << 20];
   if (!strcmp(argv[1], "mkimg")) {
      size_t n = 0;
      for (int i = 2; i < argc; i++) n += (size_t)snprintf(args + n, sizeof args - n, "%s%s", i > 2 ? " " : "", argv[i]);
      return MkImg(args);
   }
   Image *im = argc > 2 ? Open(argv[2]) : NULL;
   if (!im) return 1;
   if (!strcmp(argv[1], "list") && argc == 3) {
      char name[17], id[3], dos[3];
      d64_dir_t it;
      d64_entry_t e;
      if (d64_header(&im->disk, name, id, dos) || d64_dir_first(&im->disk, &it)) return 1;
      printf("\"%s\" %s\n", name, id);
      while (d64_dir_next(&im->disk, &it, &e) > 0)
         if (e.type) printf("\"%s\" %s %u\n", e.name, DIRTYPES[e.type & 7], (unsigned)e.blocks);
      printf("%d blocks free\n", d64_blocks_free(&im->disk));
      return 0;
   }
   if (!strcmp(argv[1], "read") && argc == 4) {
      d64_entry_t e;
      d64_file_t f;
      static uint8_t buf[1 << 20];
      if (d64_find(&im->disk, argv[3], &e) != 1 || d64_file_open(&im->disk, &e, &f)) { puts("none"); return 0; }
      size_t n = 0;
      int k;
      while ((k = d64_file_read(&im->disk, &f, buf + n, sizeof buf - n)) > 0) n += (size_t)k;
      PutHex(stdout, buf, n);
      putchar('\n');
      return 0;
   }
   return 2;
}

int main(int argc, char **argv)
{
   if (argc >= 2 && (!strcmp(argv[1], "mkimg") || !strcmp(argv[1], "list") || !strcmp(argv[1], "read"))) return OneShot(argc, argv);
   if (argc != 4) return 2;
   FILE *in = fopen(argv[1], "r"), *out = fopen(argv[2], "w");
   if (!in || !out) return 2;
   Card = argv[3];
   tdrive_init(&Drive);
   Host.mount = HostMount;
   Host.create = HostCreate;
   Host.unmount = HostUnmount;
   Host.chdir = HostChdir;
   Host.hf_open = HostHfOpen;
   Host.hf_read = HostHfRead;
   Host.hf_close = HostHfClose;
   tdrive_set_host(&Drive, &Host);
   tdrive_attach(&Drive, 0, NULL, 1);
   tdrive_attach(&Drive, 1, NULL, 1);

   static char line[1 << 20];
   static uint8_t buf[1 << 19];
   while (fgets(line, sizeof line, in)) {
      line[strcspn(line, "\r\n")] = 0;
      char *cmd = strtok(line, " ");
      if (!cmd || !strcmp(cmd, "quit")) break;
      if (!strcmp(cmd, "devices")) {
         int d0 = atoi(strtok(NULL, " ")), d1 = atoi(strtok(NULL, " "));
         tdrive_set_devices(&Drive, (uint8_t)d0, (uint8_t)d1);
         fputs("ok", out);
      } else if (!strcmp(cmd, "attach")) {
         int u = atoi(strtok(NULL, " "));
         char *path = strtok(NULL, " ");
         Image *im = strcmp(path, "-") ? Load(path, "") : NULL;
         if (strcmp(path, "-") && !im) fputs("error", out);
         else { tdrive_attach(&Drive, u, im ? &im->disk : NULL, 1); fputs("ok", out); }
      } else if (!strcmp(cmd, "colours")) {
         char *c = strtok(NULL, " ");
         snprintf(Colours, sizeof Colours, "%s", strcmp(c, "-") ? c : "");
         fputs("ok", out);
      } else if (!strcmp(cmd, "listen")) {
         int dev = atoi(strtok(NULL, " ")), sa = atoi(strtok(NULL, " "));
         int n = Hex(strtok(NULL, " "), buf, sizeof buf);
         uint8_t st = Box(TD_LISTEN, (uint8_t)dev, NULL);
         st |= Box(TD_SECOND, (uint8_t)sa, NULL);
         for (int i = 0; i < n; i++) st |= Box(TD_CIOUT, buf[i], NULL);
         st |= Box(TD_UNLSN, 0, NULL);
         fprintf(out, "%d", st);
      } else if (!strcmp(cmd, "get") || !strcmp(cmd, "talk")) {
         bool one = !strcmp(cmd, "get");
         int dev = atoi(strtok(NULL, " ")), sa = atoi(strtok(NULL, " "));
         uint8_t d, st = 0;
         size_t n = 0;
         Box(TD_TALK, (uint8_t)dev, NULL);
         Box(TD_TKSA, (uint8_t)sa, NULL);
         while (n < sizeof buf) {
            st = Box(TD_ACPTR, 0, &d);
            if (st & 0x02) break;
            buf[n++] = d;
            if ((st & 0x40) || one) break;
         }
         Box(TD_UNTLK, 0, NULL);
         if (one) fprintf(out, "%d %d", n ? buf[0] : -1, st);
         else { PutHex(out, buf, n); fprintf(out, " %d", st); }
      } else if (!strcmp(cmd, "dumpunit")) {
         int u = atoi(strtok(NULL, " "));
         char *path = strtok(NULL, " ");
         d64_t *d = Drive.unit[u].disk;
         Image *im = NULL;
         for (int i = 0; i < NImages; i++) if (&Images[i]->disk == d) im = Images[i];
         fputs(im && !Write(path, im->data, im->len) ? "ok" : "error", out);
      } else if (!strcmp(cmd, "dumpcard")) {
         char *name = strtok(NULL, " "), *path = strtok(NULL, " ");
         Image *im = Mounted(name);
         if (im) fputs(Write(path, im->data, im->len) ? "error" : "ok", out);
         else {
            char src[512];
            CardPath(src, sizeof src, name);
            FILE *f = fopen(src, "rb");
            size_t n = f ? fread(buf, 1, sizeof buf, f) : 0;
            if (f) fclose(f);
            fputs(f && !Write(path, buf, n) ? "ok" : "error", out);
         }
      } else if (!strcmp(cmd, "readfile")) {
         int u = atoi(strtok(NULL, " "));
         char *name = strtok(NULL, " ");
         d64_t *d = Drive.unit[u].disk;
         d64_entry_t e;
         d64_file_t f;
         if (!d || d64_find(d, name, &e) != 1 || d64_file_open(d, &e, &f)) fputs("none", out);
         else {
            size_t n = 0;
            int k;
            while ((k = d64_file_read(d, &f, buf + n, sizeof buf - n)) > 0) n += (size_t)k;
            PutHex(out, buf, n);
         }
      } else if (!strcmp(cmd, "mkimg")) {
         fputs(MkImg(strtok(NULL, "")) ? "error" : "ok", out);
      } else fputs("error", out);
      fputc('\n', out);
      fflush(out);
   }
   return 0;
}
