// SPDX-License-Identifier: MIT
// disk_image_harness new KIND: formats a blank D64, D71 or D81 in memory, saves a 600-byte file on it, reads it
//   back, and prints "free=<before>,<after> blocks=<n> first=<track>/<sector> same=<0|1>".
// disk_image_harness size|exact BYTES: prints the format and track count d64_open_size (or d64_open_exact) picks for
//   a file of that size, or "none".
// disk_image_harness wrap: a file whose last sector is past every track with room, appended to after a scratch
//   frees tracks earlier in the allocation order; prints "append=<rc> write=<rc> close=<rc> same=<0|1>".
// disk_image_harness closefail new|append|copy N: the Nth sector write of d64_close_write fails; prints
//   "close=<rc> free=<before>,<after> files=<n> old=<blocks>,<0|1>" (old: the file an append or copy started from).
// disk_image_harness replace fit|full|locked: "@:" over a file, with room for both, without room until the old one's
//   blocks are freed, or over a locked file; prints "create=<rc> write=<rc> close=<rc> free=<before>,<after> files=<n> data=<old|new|none>".
// disk_image_harness dir fits|small|unreadable|loop: d64_build_dir with room, with a 16-byte buffer, with every sector
//   read failing, or with a directory sector linking to itself; prints "dir=<rc>" ("dir=ok" for a positive length).
// disk_image_harness scratch40: on a 40-track D64, scratches a file whose chain runs 17/0 -> 36/0 -> 17/10; prints
//   "scratch=<rc> files=<n> free=<before>,<after>".
// disk_image_harness writefail new|replace|reuse: d64_write runs out of room, then the caller writes again and closes
//   the handle anyway (reuse: after saving a file C into the blocks the failed write freed); prints "write=<rc>
//   again=<rc> close=<rc> free=<before>,<after> files=<n> data=<old|none>", and for reuse " other=<new|bad|none>".
// disk_image_harness partition validate|scratch|wild|replace|append|copy (wild: a scratch whose entry says 39/30 and 65535 blocks): a D81 with a file and a 1581 partition (type 5, 10/0-12/39)
//   whose first sector's bytes 0/1 name the file's first sector; prints "<op>=<rc> free=<before>,<after> run=<blocks of it in use>
//   file=<0|1> files=<n>".
// disk_image_harness growfail d64|dnp: a full directory grows for a ninth file, over a sector of old data, with every write of the
//   save failing in turn; prints how many did, the blocks lost and the times the directory did not list its eight files.
// disk_image_harness scratchfail d64|dnp: a scratch (dnp: also a directory's removal) with every write failing in turn; prints how
//   many did and the times an entry was left whose blocks the BAM shows free.
// disk_image_harness validateread d64|d81|dnp: validates a disk with a 20-block file while its first, then its third sector cannot be
//   read, then is marked bad in an error table, and with its third sector linking to track 255 (a D64 or D81 has none, nor this dnp);
//   then a disk with a REL file whose first side sector (d81, dnp: super side sector) cannot be read;
//   prints "first=<rc>,<0|1> third=<rc>,<0|1> marked=<rc>,<0|1> link=<rc> side=<rc>,<0|1>" (1: the image is as it was).
// disk_image_harness validategeos d64|d71|d81|dnp: validates a GEOS disk with a sequential and a VLIR file and a second VLIR file on the
//   border sector (dnp: the same again in a sub-directory);
//   then a disk of files that only look like GEOS files, or link off the disk, and a header with a border sector but no GEOS signature,
//   then that header signed, with its border sector off the disk;
//   prints "validate=<rc> bam=<0|1> record=<rc>,<0|1> others=<rc>,<0|1> offdisk=<rc>,<0|1>" (1: the image is as it was; on the first
//   its BAM has the info blocks, records and borders taken; record: one of its VLIR records cannot be read).
// disk_image_harness dnp OP: a CMD native partition laid out by hand (not by the engine's own format), then:
//   sectors: 255 tracks, the most a partition has; prints "sectors=<n>".
//   blocks: allocates and frees 1/64 and 9/1; prints the BAM bytes and what a taken block's allocation answers.
//   wrap: with room only at 1/70 and in 1/35-1/63, saves a file from the last track, then one that does not fit.
//   grow: fills the root's and a sub-directory's first sector; prints where each grew to and the DIR entry's block count.
//   limit: a directory of 254 sectors, all full; prints what the check and a save answer and that nothing was written.
//   badlinks: a directory sector the BAM shows free, links into the BAM, round in a loop and to nowhere, then a sub-directory whose
//     link to its entry names another's; prints the errors and both entries' block counts after it grew.
//   patterns: "*" with a DIR entry first in the directory, for scratch and for copy.
//   format: the engine's quick and full format against the hand-made partition; prints "quick=<0|1> full=<0|1> root=<0|1>".
//   validate: 70 tracks, nested directories, an unclosed file and a scrambled BAM; prints whether the BAM comes back.
//   badtree: a directory that holds itself, then two files with one chain that loops; prints the errors and that the BAM is as it was.
//   dirs: makes, enters and removes directories, with each refusal.
//   dirfail: every write of d64_dir_make failing in turn; prints how many did and that no block was lost.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "../DiskImage/DiskImage.h"

static uint8_t Image[819200 + 3200];
static d64_mem_t Mem;
static d64_write_fn MemWrite;
static int FailIn;   // the write this many writes from now fails; 0 = none

static int CountedWrite(void *Ctx, uint8_t Track, uint8_t Sector, const uint8_t *Buf)
{
   if (FailIn && --FailIn == 0) return -1;
   return MemWrite(Ctx, Track, Sector, Buf);
}

static int BlankImage(d64_t *Disk, size_t Size)
{
   memset(Image, 0, sizeof Image);
   d64_mem_init(&Mem, Image, Size);
   if (d64_open_mem(Disk, &Mem) || d64_format_blank(Disk, "TEST", "TR")) return 1;
   MemWrite = Disk->write;
   Disk->write = CountedWrite;
   FailIn = 0;
   return 0;
}

static int BlankD64(d64_t *Disk) { return BlankImage(Disk, 174848); }

static void Fill(uint8_t *Data, size_t Size, uint8_t Seed)
{
   for (size_t i = 0; i < Size; i++) Data[i] = (uint8_t)(i * 7 + Seed);
}

static int Save(d64_t *Disk, const char *Name, const uint8_t *Data, size_t Size)
{
   d64_wfile_t Out;
   if (d64_create(Disk, Name, 2, 0, &Out) || d64_write(Disk, &Out, Data, Size) != (int)Size) return 1;
   return d64_close_write(Disk, &Out);
}

// 1 if the file reads back as Data, 0 if it differs, -1 if it is not there
static int Same(d64_t *Disk, const char *Name, const uint8_t *Data, size_t Size)
{
   static uint8_t Back[8192];
   d64_entry_t Entry;
   d64_file_t In;
   if (d64_find(Disk, Name, &Entry) != 1 || d64_file_open(Disk, &Entry, &In)) return -1;
   int Got = d64_file_read(Disk, &In, Back, sizeof Back);
   return Got == (int)Size && !memcmp(Data, Back, Size);
}

static int Files(d64_t *Disk)
{
   d64_dir_t It;
   d64_entry_t Entry;
   int n = 0;
   if (d64_dir_first(Disk, &It)) return -1;
   while (d64_dir_next(Disk, &It, &Entry) > 0) n += Entry.type != 0;
   return n;
}

static void UseTrack(d64_t *Disk, uint8_t Track)
{
   uint8_t Nt, Ns;
   for (uint8_t s = 0; s < d64_sectors_in_track(Disk, Track); s++) d64_block_alloc(Disk, Track, s, &Nt, &Ns);
}

static int Wrap(void)
{
   uint8_t Data[1200];
   d64_t Disk;
   d64_wfile_t Out;
   d64_entry_t Entry;

   Fill(Data, sizeof Data, 1);
   if (BlankD64(&Disk)) return 1;
   for (uint8_t t = 1; t <= 35; t++) if (t != 18 && t != 26) UseTrack(&Disk, t);
   if (Save(&Disk, "LOG", Data, 600)) return 1;
   UseTrack(&Disk, 26);
   for (uint8_t t = 1; t <= 25; t++)
      if (t != 18) for (uint8_t s = 0; s < d64_sectors_in_track(&Disk, t); s++) d64_block_free(&Disk, t, s);
   if (d64_find(&Disk, "LOG", &Entry) != 1 || Entry.track != 26) return 1;

   int Append = d64_append(&Disk, "LOG", &Out), Write = 0, Close = 0;
   if (!Append) Write = d64_write(&Disk, &Out, Data + 600, 600);
   if (Write == 600) Close = d64_close_write(&Disk, &Out);
   printf("append=%d write=%d close=%d same=%d\n", Append, Write, Close, Same(&Disk, "LOG", Data, sizeof Data) == 1);
   return 0;
}

static int CloseFail(const char *How, int Nth)
{
   static const char *const Src[] = { "OLD" };
   uint8_t Data[600];
   d64_t Disk;
   d64_wfile_t Out;
   d64_entry_t Entry;
   int Before, Close;

   Fill(Data, sizeof Data, 3);
   if (BlankD64(&Disk) || Save(&Disk, "OLD", Data, 400)) return 1;
   Before = d64_blocks_free(&Disk);
   if (!strcmp(How, "new"))
   {
      if (d64_create(&Disk, "NEW", 2, 0, &Out) || d64_write(&Disk, &Out, Data, 10) != 10) return 1;
      FailIn = Nth;
      Close = d64_close_write(&Disk, &Out);
   }
   else if (!strcmp(How, "append"))
   {
      if (d64_append(&Disk, "OLD", &Out) || d64_write(&Disk, &Out, Data + 400, 200) != 200) return 1;
      FailIn = Nth;
      Close = d64_close_write(&Disk, &Out);
   }
   else if (!strcmp(How, "copy"))
   {
      FailIn = Nth + 4;   // before the close: d64_create's BAM and directory writes, d64_write's BAM write and full sector
      Close = d64_copy(&Disk, "B", Src, 1);
   }
   else return 2;
   FailIn = 0;
   int Old = Same(&Disk, "OLD", Data, 400);
   d64_find(&Disk, "OLD", &Entry);
   printf("close=%d free=%d,%d files=%d old=%u,%d\n", Close, Before, d64_blocks_free(&Disk), Files(&Disk), Entry.blocks,
          Old == 1 && (Entry.type & 0x80));
   return 0;
}

static int Replace(const char *How)
{
   static uint8_t Old[2540], New[5080];
   d64_t Disk;
   d64_wfile_t Out;
   uint8_t Nt, Ns;
   int Before, Create, Write = 0, Close = 0;

   Fill(Old, sizeof Old, 5);
   Fill(New, sizeof New, 9);
   if (BlankD64(&Disk) || Save(&Disk, "A", Old, sizeof Old)) return 1;
   if (!strcmp(How, "full"))
   {
      // 15 blocks free: room for the 20-block new file only once the old file's 10 are freed
      for (uint8_t t = 1; t <= 35; t++)
         for (uint8_t s = 0; t != 18 && s < d64_sectors_in_track(&Disk, t) && d64_blocks_free(&Disk) > 15; s++)
            d64_block_alloc(&Disk, t, s, &Nt, &Ns);
   }
   else if (!strcmp(How, "locked"))
   {
      if (d64_lock(&Disk, "A", 1) != 1) return 1;
   }
   else if (strcmp(How, "fit")) return 2;
   Before = d64_blocks_free(&Disk);
   Create = d64_create(&Disk, "A", 2, 1, &Out);
   if (!Create) Write = d64_write(&Disk, &Out, New, sizeof New);
   if (!Create && Write == (int)sizeof New) Close = d64_close_write(&Disk, &Out);
   int IsOld = Same(&Disk, "A", Old, sizeof Old), IsNew = Same(&Disk, "A", New, sizeof New);
   printf("create=%d write=%d close=%d free=%d,%d files=%d data=%s\n", Create, Write, Close, Before, d64_blocks_free(&Disk),
          Files(&Disk), IsNew == 1 ? "new" : IsOld == 1 ? "old" : "none");
   return 0;
}

static int FailedRead(void *Ctx, uint8_t Track, uint8_t Sector, uint8_t *Buf)
{
   (void)Ctx; (void)Track; (void)Sector; (void)Buf;
   return -1;
}

static int Dir(const char *How)
{
   static uint8_t Listing[8192];
   uint8_t Data[300], Block[D64_SECTOR];
   d64_t Disk;
   size_t Cap = sizeof Listing;

   Fill(Data, sizeof Data, 11);
   if (BlankD64(&Disk) || Save(&Disk, "ONE", Data, sizeof Data)) return 1;
   if (!strcmp(How, "small")) Cap = 16;
   else if (!strcmp(How, "unreadable")) Disk.read = FailedRead;
   else if (!strcmp(How, "loop"))
   {
      if (d64_block_read(&Disk, 18, 1, Block)) return 1;
      Block[0] = 18; Block[1] = 1;
      if (d64_block_write(&Disk, 18, 1, Block)) return 1;
   }
   else if (strcmp(How, "fits")) return 2;
   int Result = d64_build_dir(&Disk, NULL, Listing, Cap);
   if (Result > 0) printf("dir=ok\n");
   else printf("dir=%d\n", Result);
   return 0;
}

static int Scratch40(void)
{
   uint8_t Data[100], Block[D64_SECTOR], Nt, Ns;
   d64_t Disk;
   d64_entry_t Entry;

   Fill(Data, sizeof Data, 13);
   if (BlankImage(&Disk, 196608) || Disk.tracks != 40 || Save(&Disk, "F", Data, sizeof Data)) return 1;
   if (d64_find(&Disk, "F", &Entry) != 1 || Entry.track != 17 || Entry.sector != 0) return 1;
   // tracks 36-40 are not in the BAM, so 36/0 is written as other DOSes and tools do: without allocating it
   if (d64_block_alloc(&Disk, 17, 10, &Nt, &Ns) || d64_block_read(&Disk, 17, 0, Block)) return 1;
   Block[0] = 36; Block[1] = 0;
   if (d64_block_write(&Disk, 17, 0, Block)) return 1;
   Block[0] = 17; Block[1] = 10;
   if (d64_block_write(&Disk, 36, 0, Block)) return 1;
   Block[0] = 0; Block[1] = 99;
   if (d64_block_write(&Disk, 17, 10, Block)) return 1;
   int Before = d64_blocks_free(&Disk), Scratch = d64_scratch(&Disk, "F");
   printf("scratch=%d files=%d free=%d,%d\n", Scratch, Files(&Disk), Before, d64_blocks_free(&Disk));
   return 0;
}

static int WriteFail(const char *How)
{
   static uint8_t Old[2540], New[5080];
   d64_t Disk;
   d64_wfile_t Out;
   uint8_t Nt, Ns;
   int Replace = !strcmp(How, "replace"), Reuse = !strcmp(How, "reuse");

   if (!Replace && !Reuse && strcmp(How, "new")) return 2;
   Fill(Old, sizeof Old, 5);
   Fill(New, sizeof New, 9);
   if (BlankD64(&Disk) || Save(&Disk, "A", Old, sizeof Old)) return 1;
   // 15 blocks free: the 20-block new file runs out of room
   for (uint8_t t = 1; t <= 35; t++)
      for (uint8_t s = 0; t != 18 && s < d64_sectors_in_track(&Disk, t) && d64_blocks_free(&Disk) > 15; s++)
         d64_block_alloc(&Disk, t, s, &Nt, &Ns);
   int Before = d64_blocks_free(&Disk);
   if (d64_create(&Disk, Replace ? "A" : "B", 2, Replace, &Out)) return 1;
   int Write = d64_write(&Disk, &Out, New, sizeof New);
   if (Reuse && Save(&Disk, "C", New, 15 * 254)) return 1;
   int Again = d64_write(&Disk, &Out, New, 300);
   int Close = d64_close_write(&Disk, &Out);
   int Other = Reuse ? Same(&Disk, "C", New, 15 * 254) : 0;
   printf("write=%d again=%d close=%d free=%d,%d files=%d data=%s%s\n", Write, Again, Close, Before, d64_blocks_free(&Disk),
          Files(&Disk), Same(&Disk, "A", Old, sizeof Old) == 1 ? "old" : "none",
          !Reuse ? "" : Other == 1 ? " other=new" : Other == 0 ? " other=bad" : " other=none");
   return 0;
}

static int Partition(const char *Op)
{
   static const char *const Src[] = { "PART" };
   uint8_t Data[600], Nt, Ns;
   d64_t Disk;
   d64_entry_t Entry;
   d64_wfile_t Out;
   int Result = -99, Used = 0;

   Fill(Data, sizeof Data, 3);
   if (BlankImage(&Disk, 819200) || Save(&Disk, "F", Data, sizeof Data) || d64_find(&Disk, "F", &Entry) != 1) return 1;
   for (uint8_t t = 10; t <= 12; t++) UseTrack(&Disk, t);
   Image[d64_sector_offset(&Disk, 10, 0)] = Entry.track;
   Image[d64_sector_offset(&Disk, 10, 0) + 1] = Entry.sector;
   uint8_t *Slot = Image + d64_sector_offset(&Disk, 40, 3) + 32;
   Slot[2] = 0x85; Slot[3] = 10; Slot[4] = 0;
   memset(Slot + 5, 0xA0, 16); memcpy(Slot + 5, "PART", 4);
   Slot[30] = 120;
   int Before = d64_blocks_free(&Disk);
   if (!strcmp(Op, "validate")) Result = d64_validate(&Disk);
   else if (!strcmp(Op, "scratch")) Result = d64_scratch(&Disk, "PART");
   else if (!strcmp(Op, "wild"))
   {
      Slot[3] = 39; Slot[4] = 30; Slot[30] = Slot[31] = 0xFF;
      Result = d64_scratch(&Disk, "PART");
      Before = d64_block_alloc(&Disk, 40, 3, &Nt, &Ns);          // the directory's own sector is still taken
   }
   else if (!strcmp(Op, "append")) Result = d64_append(&Disk, "PART", &Out);
   else if (!strcmp(Op, "copy")) Result = d64_copy(&Disk, "NEW", Src, 1);
   else if (!strcmp(Op, "replace"))
   {
      if (d64_create(&Disk, "PART", 2, 1, &Out) || d64_write(&Disk, &Out, Data, 10) != 10) return 1;
      Result = d64_close_write(&Disk, &Out);
   }
   else return 2;
   int After = d64_blocks_free(&Disk);
   int FileUsed = d64_block_alloc(&Disk, Entry.track, Entry.sector, &Nt, &Ns) == D64_E_EXISTS;
   for (uint8_t t = 10; t <= 12; t++)
      for (uint8_t s = 0; s < 40; s++) Used += d64_block_alloc(&Disk, t, s, &Nt, &Ns) == D64_E_EXISTS;
   printf("%s=%d free=%d,%d run=%d file=%d files=%d\n", Op, Result, Before, After, Used,
          FileUsed && Same(&Disk, "F", Data, sizeof Data) == 1, Files(&Disk));
   return 0;
}

// A blank native partition as VICE's format leaves it: 1/0-1/34 used, every other bit set
static int BlankDnp(d64_t *Disk, uint8_t *Data, unsigned Tracks)
{
   uint8_t *Header = Data + 256, *Bam = Data + 2 * 256;

   memset(Data, 0, Tracks * 65536u);
   Header[0] = 1; Header[1] = 34; Header[2] = 'H';
   memset(Header + 4, 0xA0, 25);
   memcpy(Header + 4, "TEST", 4); memcpy(Header + 0x16, "TR", 2); memcpy(Header + 0x19, "1H", 2);
   Header[0x20] = Header[0x21] = 1;
   memset(Bam, 0xFF, 32 * 256);
   memset(Bam, 0, 32 + 4);
   Bam[2] = 'H'; Bam[3] = (uint8_t)~'H'; Bam[4] = 'T'; Bam[5] = 'R'; Bam[6] = 0xC0; Bam[8] = (uint8_t)Tracks;
   Bam[32 + 4] = 0x1F;
   Data[34 * 256 + 1] = 0xFF;
   d64_mem_init(&Mem, Data, Tracks * 65536u);
   if (d64_open_mem_dnp(Disk, &Mem)) return 1;
   MemWrite = Disk->write;
   Disk->write = CountedWrite;
   FailIn = 0;
   return 0;
}

static int DnpSectors(void)
{
   uint8_t *Data = (uint8_t *)malloc(255 * 65536u);
   d64_t Disk;

   if (!Data || BlankDnp(&Disk, Data, 255)) return 1;
   printf("sectors=%d\n", d64_sectors(&Disk));
   free(Data);
   return 0;
}

static uint8_t *DnpBam(uint8_t Track) { return Image + 2 * 256 + Track * 32; }

static int DnpBlocks(void)
{
   d64_t Disk;
   uint8_t Nt, Ns;

   if (BlankDnp(&Disk, Image, 10)) return 1;
   int Before = d64_blocks_free(&Disk);
   int First = d64_block_alloc(&Disk, 1, 64, &Nt, &Ns), Second = d64_block_alloc(&Disk, 9, 1, &Nt, &Ns);
   printf("alloc=%d,%d bits=%02x,%02x free=%d,%d", First, Second, DnpBam(1)[8], DnpBam(9)[0], Before, d64_blocks_free(&Disk));
   int Taken = d64_block_alloc(&Disk, 1, 64, &Nt, &Ns);
   printf(" taken=%d,%u/%u", Taken, Nt, Ns);
   First = d64_block_free(&Disk, 1, 64); Second = d64_block_free(&Disk, 9, 1);
   printf(" freed=%d,%d bits=%02x,%02x\n", First, Second, DnpBam(1)[8], DnpBam(9)[0]);
   return 0;
}

static int DnpWrap(void)
{
   uint8_t Data[300];
   d64_t Disk;
   d64_wfile_t Out;
   d64_entry_t Entry;
   uint8_t Block[D64_SECTOR];

   Fill(Data, sizeof Data, 1);
   if (BlankDnp(&Disk, Image, 3)) return 1;
   memset(DnpBam(1) + 8, 0, 24); memset(DnpBam(2), 0, 64);
   d64_block_free(&Disk, 3, 255);
   if (Save(&Disk, "END", Data, 10)) return 1;
   d64_block_free(&Disk, 1, 70);
   if (d64_append(&Disk, "END", &Out) || d64_write(&Disk, &Out, Data + 10, 290) != 290 || d64_close_write(&Disk, &Out)) return 1;
   if (d64_find(&Disk, "END", &Entry) != 1 || d64_block_read(&Disk, Entry.track, Entry.sector, Block)) return 1;
   printf("first=%u/%u next=%u/%u same=%d", Entry.track, Entry.sector, Block[0], Block[1], Same(&Disk, "END", Data, 300));
   printf(" full=%d free=%d allocatable=%d\n", d64_create(&Disk, "MORE", 2, 0, &Out), d64_blocks_free(&Disk),
          d64_blocks_allocatable(&Disk));
   return 0;
}

static int SaveMany(d64_t *Disk, char Letter, int Count)
{
   char Name[3] = { Letter, 0, 0 };
   for (int i = 0; i < Count; i++)
   {
      Name[1] = (char)('A' + i);
      if (Save(Disk, Name, (const uint8_t *)"X", 1)) return 1;
   }
   return 0;
}

static int DnpGrow(void)
{
   d64_t Disk;
   d64_dir_t It;
   d64_entry_t Entry;
   uint8_t t = 0, s = 0, Header[D64_SECTOR];

   if (BlankDnp(&Disk, Image, 3) || d64_dir_make(&Disk, "SUB") || SaveMany(&Disk, 'R', 7)) return 1;
   int Room = d64_dir_room(&Disk, &t, &s);
   if (SaveMany(&Disk, 'S', 1)) return 1;
   printf("room=%d root=%u/%u", Room, Image[34 * 256], Image[34 * 256 + 1]);
   if (d64_dir_enter(&Disk, "SUB") || SaveMany(&Disk, 'T', 9) || d64_block_read(&Disk, Disk.hdr_t, Disk.hdr_s, Header)) return 1;
   const uint8_t *First = Image + (Header[0] - 1) * 65536u + Header[1] * 256u;
   printf(" sub=%u/%u->%u/%u check=%d files=%d", Header[0], Header[1], First[0], First[1], d64_dir_check(&Disk, &t, &s), Files(&Disk));
   d64_dir_root(&Disk);
   if (d64_dir_first(&Disk, &It) || d64_dir_next(&Disk, &It, &Entry) != 1) return 1;
   printf(" type=%02x blocks=%u files=%d\n", Entry.type, Entry.blocks, Files(&Disk));
   return 0;
}

static int DnpLimit(void)
{
   static uint8_t Before[sizeof Image];
   d64_t Disk;
   d64_wfile_t Out;
   uint8_t t, s;
   char Name[17];

   if (BlankDnp(&Disk, Image, 12)) return 1;
   for (int i = 0; i < 254 * 8; i++)
   {
      snprintf(Name, sizeof Name, "F%d", i);
      if (Save(&Disk, Name, (const uint8_t *)"X", 1)) return 1;
   }
   memcpy(Before, Image, sizeof Image);
   int Room = d64_dir_room(&Disk, &t, &s), Create = d64_create(&Disk, "MORE", 2, 0, &Out);
   printf("room=%d create=%d files=%d same=%d\n", Room, Create, Files(&Disk), !memcmp(Before, Image, sizeof Image));
   return 0;
}

static int DnpBadLinks(void)
{
   d64_t Disk;
   uint8_t t, s;

   if (BlankDnp(&Disk, Image, 3) || SaveMany(&Disk, 'F', 8)) return 1;
   DnpBam(1)[34 / 8] |= 0x80 >> 34 % 8;
   int Free = d64_dir_room(&Disk, &t, &s);
   Image[34 * 256] = 1; Image[34 * 256 + 1] = 2;
   int Bam = d64_dir_check(&Disk, &t, &s);
   Image[34 * 256 + 1] = 34;
   int Loop = d64_dir_check(&Disk, &t, &s);
   Image[256] = 0;
   int None = d64_dir_check(&Disk, &t, &s);
   printf("free=%d bam=%d loop=%d none=%d", Free, Bam, Loop, None);

   if (BlankDnp(&Disk, Image, 3) || d64_dir_make(&Disk, "SUB") || d64_dir_make(&Disk, "SUB2") || d64_dir_enter(&Disk, "SUB")) return 1;
   Image[(Disk.hdr_t - 1) * 65536u + Disk.hdr_s * 256u + 0x26] = 34;   // SUB2's slot
   if (SaveMany(&Disk, 'G', 9)) return 1;
   printf(" parent=%u,%u files=%d\n", Image[34 * 256 + 30], Image[34 * 256 + 32 + 30], Files(&Disk));
   return 0;
}

static int DnpPatterns(void)
{
   static const char *const Any[] = { "*" };
   uint8_t Data[600];
   d64_t Disk;
   d64_entry_t Entry;

   Fill(Data, sizeof Data, 5);
   if (BlankDnp(&Disk, Image, 3)) return 1;
   int Before = d64_blocks_free(&Disk);
   if (d64_dir_make(&Disk, "SUB") || Save(&Disk, "F", Data, sizeof Data)) return 1;
   int Copy = d64_copy(&Disk, "COPY", Any, 1), Copied = Same(&Disk, "COPY", Data, sizeof Data);
   int Scratched = d64_scratch(&Disk, "*");
   d64_dir_t It;
   if (d64_dir_first(&Disk, &It) || d64_dir_next(&Disk, &It, &Entry) != 1) return 1;
   printf("copy=%d,%d scratch=%d left=%s,%d entry=%d used=%d\n", Copy, Copied, Scratched, Entry.name, Files(&Disk),
          d64_scratch_entry(&Disk, &Entry), Before - d64_blocks_free(&Disk));
   return 0;
}

static int DnpFormat(void)
{
   static uint8_t Blank[12 * 65536];
   d64_t Disk;

   if (BlankDnp(&Disk, Image, 12)) return 1;
   memcpy(Blank, Image, sizeof Blank);
   int Root = 1, Match[2];
   for (int Full = 0; Full < 2; Full++)
   {
      if (Save(&Disk, "F", Blank, 3000) || d64_dir_make(&Disk, "SUB") || d64_dir_enter(&Disk, "SUB")) return 1;
      if (d64_format(&Disk, "TEST", Full ? "TR" : NULL)) return 1;
      Root &= Disk.hdr_t == 1 && Disk.hdr_s == 1;
      Match[Full] = !memcmp(Image, Blank, Full ? sizeof Blank : 35 * 256u);   // a quick one leaves the data area
   }
   printf("quick=%d full=%d root=%d\n", Match[0], Match[1], Root);
   return 0;
}

static int DnpValidate(void)
{
   static uint8_t Data[8000], Good[32 * 256];
   const unsigned Tracks = 70;
   uint8_t *Big = (uint8_t *)malloc(Tracks * 65536u);
   d64_t Disk;
   d64_wfile_t Out;
   d64_rel_t Rel;

   Fill(Data, sizeof Data, 11);
   if (!Big || BlankDnp(&Disk, Big, Tracks)) return 1;
   memset(Big + 512 + 32 + 8, 0, 64 * 32 - 8);                   // from here on everything lands on track 65 and up, past the first part
   if (d64_dir_make(&Disk, "A") || d64_dir_enter(&Disk, "A") || SaveMany(&Disk, 'F', 9)) return 1;
   if (d64_dir_make(&Disk, "B") || d64_dir_enter(&Disk, "B") || Save(&Disk, "DEEP", Data, sizeof Data)) return 1;
   if (d64_rel_create(&Disk, "REL", 100, &Rel) || d64_rel_extend(&Disk, &Rel, 400) || d64_rel_flush(&Disk, &Rel)) return 1;
   d64_dir_up(&Disk);
   memset(Big + 512 + 32 + 8, 0xFF, 64 * 32 - 8);
   d64_dir_root(&Disk);
   if (Save(&Disk, "LOW", Data, sizeof Data)) return 1;
   memcpy(Good, Big + 512, sizeof Good);
   if (d64_create(&Disk, "SPLAT", 2, 0, &Out) || d64_write(&Disk, &Out, Data, 1000) != 1000) return 1;
   for (unsigned i = 32; i < 32 * (Tracks + 1); i++) Big[512 + i] = (uint8_t)(Big[512 + i] * 5 + i);
   d64_dir_enter(&Disk, "A");
   int Deleted = d64_validate(&Disk), InA = Files(&Disk);
   int Bam = !memcmp(Good, Big + 512, sizeof Good);
   d64_dir_enter(&Disk, "B");
   int Deep = Same(&Disk, "DEEP", Data, sizeof Data);
   d64_dir_root(&Disk);
   printf("validate=%d bam=%d in-use=%d deep=%d root=%d\n", Deleted, Bam, InA, Deep, Files(&Disk));
   free(Big);
   return 0;
}

static int DnpBadTree(void)
{
   static uint8_t Bam[32 * 256];
   d64_t Disk;
   d64_entry_t Entry;
   uint8_t Block[D64_SECTOR];

   if (BlankDnp(&Disk, Image, 3) || d64_dir_make(&Disk, "SELF")) return 1;
   Image[34 * 256 + 3] = 1; Image[34 * 256 + 4] = 1;            // the DIR entry leads to the root, which holds it
   memcpy(Bam, Image + 512, sizeof Bam);
   int Self = d64_validate(&Disk), Same1 = !memcmp(Bam, Image + 512, sizeof Bam);
   int Remove = d64_dir_remove(&Disk, "SELF");
   if (BlankDnp(&Disk, Image, 3) || Save(&Disk, "F", Image, 600) || d64_find(&Disk, "F", &Entry) != 1) return 1;
   if (d64_block_read(&Disk, 1, 66, Block)) return 1;
   Block[0] = Entry.track; Block[1] = Entry.sector;
   if (d64_block_write(&Disk, 1, 66, Block)) return 1;
   memcpy(Bam, Image + 512, sizeof Bam);
   int Loop = d64_validate(&Disk), Same2 = !memcmp(Bam, Image + 512, sizeof Bam);
   printf("self=%d,%d remove=%d loop=%d,%d\n", Self, Same1, Remove, Loop, Same2);
   return 0;
}

static int DnpDirs(void)
{
   d64_t Disk;
   char Name[17], Id[3], Dos[3];

   if (BlankDnp(&Disk, Image, 3)) return 1;
   int Before = d64_blocks_free(&Disk);
   int Make = d64_dir_make(&Disk, "ONE"), Again = d64_dir_make(&Disk, "ONE"), Bad = d64_dir_make(&Disk, "O*");
   if (d64_dir_enter(&Disk, "ONE") || d64_dir_make(&Disk, "TWO") || d64_dir_enter(&Disk, "TWO")) return 1;
   if (d64_header(&Disk, Name, Id, Dos)) return 1;
   printf("make=%d,%d,%d two=%s,%s,%s", Make, Again, Bad, Name, Id, Dos);
   int Up = d64_dir_up(&Disk), Empty = d64_dir_remove(&Disk, "TWO");
   int Gone = d64_dir_enter(&Disk, "TWO");
   if (Save(&Disk, "F", Image, 10)) return 1;
   int UpAgain = d64_dir_up(&Disk), Full = d64_dir_remove(&Disk, "ONE");
   if (d64_dir_enter(&Disk, "ONE") || d64_scratch(&Disk, "F") != 1) return 1;
   d64_dir_root(&Disk);
   d64_lock(&Disk, "ONE", 1);
   int Locked = d64_dir_remove(&Disk, "ONE");
   d64_lock(&Disk, "ONE", 0);
   int Removed = d64_dir_remove(&Disk, "ONE");
   printf(" up=%d,%d empty=%d gone=%d full=%d locked=%d removed=%d used=%d files=%d\n", Up, UpAgain, Empty, Gone, Full, Locked,
          Removed, Before - d64_blocks_free(&Disk), Files(&Disk));
   return 0;
}

static int DnpDirFail(void)
{
   d64_t Disk;
   int Failed = 0, Lost = 0, Left = 0;

   for (int Nth = 1; ; Nth++)
   {
      if (BlankDnp(&Disk, Image, 3)) return 1;
      int Before = d64_blocks_free(&Disk);
      FailIn = Nth;
      int Make = d64_dir_make(&Disk, "SUB");
      if (FailIn) break;                                        // past its last write
      Failed += Make < 0;
      Lost += Before - d64_blocks_free(&Disk);
      Left += Files(&Disk);
   }
   printf("failed=%d lost=%d left=%d\n", Failed, Lost, Left);
   return 0;
}

static int BlankKind(d64_t *Disk, const char *Kind)
{
   return !strcmp(Kind, "dnp") ? BlankDnp(Disk, Image, 3) : BlankD64(Disk);
}

static int GrowFail(const char *Kind)
{
   d64_t Disk;
   d64_dir_t It;
   d64_entry_t Entry;
   uint8_t Nt, Ns;
   int Failed = 0, Lost = 0, Broken = 0;

   for (int Nth = 1; ; Nth++)
   {
      if (BlankKind(&Disk, Kind) || SaveMany(&Disk, 'F', 8)) return 1;
      const uint8_t t = Disk.fmt == D64_FMT_DNP ? 1 : 18, First = t == 1 ? 34 : 1, Next = t == 1 ? 35 : 4;
      memset(Image + d64_sector_offset(&Disk, t, Next), 0xEE, 256);
      int Before = d64_blocks_free(&Disk);
      FailIn = Nth;
      int Saved = SaveMany(&Disk, 'G', 1);
      if (FailIn) break;                                        // past its last write
      Failed += Saved;
      Lost += Before - d64_blocks_free(&Disk);
      if (!Image[d64_sector_offset(&Disk, t, First)]) Lost += d64_block_alloc(&Disk, t, Next, &Nt, &Ns) == D64_E_EXISTS;
      int n = 0, r = d64_dir_first(&Disk, &It);
      while (!r && (r = d64_dir_next(&Disk, &It, &Entry)) > 0) { n++; r = 0; }
      Broken += r != 0 || n != 8;
   }
   printf("failed=%d lost=%d broken=%d\n", Failed, Lost, Broken);
   return 0;
}

static int ScratchFail(const char *Kind)
{
   uint8_t Data[600];
   d64_t Disk;
   int Failed = 0, Crossed = 0;

   Fill(Data, sizeof Data, 7);
   for (int Dir = 0; Dir <= !strcmp(Kind, "dnp"); Dir++)
      for (int Nth = 1; ; Nth++)
      {
         if (BlankKind(&Disk, Kind) || (Dir ? d64_dir_make(&Disk, "X") : Save(&Disk, "X", Data, sizeof Data))) return 1;
         int Before = d64_blocks_free(&Disk);
         FailIn = Nth;
         int Result = Dir ? d64_dir_remove(&Disk, "X") : d64_scratch(&Disk, "X");
         if (FailIn) break;
         Failed += Result < 0;
         Crossed += Files(&Disk) && d64_blocks_free(&Disk) != Before;
      }
   printf("failed=%d crossed=%d\n", Failed, Crossed);
   return 0;
}

static int Dnp(const char *Op)
{
   if (!strcmp(Op, "sectors")) return DnpSectors();
   if (!strcmp(Op, "blocks")) return DnpBlocks();
   if (!strcmp(Op, "wrap")) return DnpWrap();
   if (!strcmp(Op, "grow")) return DnpGrow();
   if (!strcmp(Op, "limit")) return DnpLimit();
   if (!strcmp(Op, "badlinks")) return DnpBadLinks();
   if (!strcmp(Op, "patterns")) return DnpPatterns();
   if (!strcmp(Op, "format")) return DnpFormat();
   if (!strcmp(Op, "validate")) return DnpValidate();
   if (!strcmp(Op, "badtree")) return DnpBadTree();
   if (!strcmp(Op, "dirs")) return DnpDirs();
   if (!strcmp(Op, "dirfail")) return DnpDirFail();
   return 2;
}

static int NewDisk(const char *Kind)
{
   static const struct { const char *Kind; size_t Size; } Kinds[] = { { "d64", 174848 }, { "d71", 349696 }, { "d81", 819200 } };
   uint8_t Data[600], Back[sizeof Data + 1];
   d64_mem_t Mem;
   d64_t Disk;
   d64_wfile_t Out;
   d64_file_t In;
   d64_entry_t Entry;
   int Before, After, Got;
   size_t Size = 0;

   for (size_t i = 0; i < sizeof Kinds / sizeof Kinds[0]; i++)
   {
      if (!strcmp(Kind, Kinds[i].Kind)) Size = Kinds[i].Size;
   }
   if (!Size) return 2;
   for (size_t i = 0; i < sizeof Data; i++) Data[i] = (uint8_t)(i * 7 + 1);

   d64_mem_init(&Mem, Image, Size);
   if (d64_open_mem(&Disk, &Mem) || d64_format_blank(&Disk, "TEST", "TR")) return 1;
   Before = d64_blocks_free(&Disk);
   if (d64_create(&Disk, "HELLO", 2, 0, &Out) || d64_write(&Disk, &Out, Data, sizeof Data) != (int)sizeof Data) return 1;
   if (d64_close_write(&Disk, &Out)) return 1;
   After = d64_blocks_free(&Disk);
   if (d64_find(&Disk, "HELLO", &Entry) != 1 || d64_file_open(&Disk, &Entry, &In)) return 1;
   Got = d64_file_read(&Disk, &In, Back, sizeof Back);
   printf("free=%d,%d blocks=%u first=%u/%u same=%d\n", Before, After, Entry.blocks, Entry.track, Entry.sector,
          Got == (int)sizeof Data && !memcmp(Data, Back, sizeof Data));
   return 0;
}

static int SizeOf(const char *Bytes, bool Exact)
{
   static const char *const Names[] = { "d64", "d71", "d81" };
   size_t Size = (size_t)strtoul(Bytes, NULL, 10);
   d64_t Disk;

   if (Exact ? d64_open_exact(&Disk, NULL, NULL, Size) : d64_open_size(&Disk, NULL, NULL, Size))
   {
      printf("none\n");
      return 0;
   }
   printf("%s %u\n", Names[Disk.fmt], Disk.tracks);
   return 0;
}

static uint8_t BadTrack, BadSector;
static d64_read_fn MemRead;

static int ReadButOne(void *Ctx, uint8_t Track, uint8_t Sector, uint8_t *Buf)
{
   return Track == BadTrack && Sector == BadSector ? -1 : MemRead(Ctx, Track, Sector, Buf);
}

static int ValidateRead(const char *Kind)
{
   static uint8_t Data[20 * 254], Good[sizeof Image], Errors[3200];
   const int Dnp = !strcmp(Kind, "dnp"), D81 = !strcmp(Kind, "d81");
   uint8_t Block[D64_SECTOR], t[3], s[3];
   d64_t Disk;
   d64_entry_t Entry;
   d64_rel_t Rel;

   if (!Dnp && !D81 && strcmp(Kind, "d64")) return 2;
   Fill(Data, sizeof Data, 17);
   if (Dnp ? BlankDnp(&Disk, Image, 3) : BlankImage(&Disk, D81 ? 819200 : 174848)) return 1;
   if (Save(&Disk, "F", Data, sizeof Data) || d64_find(&Disk, "F", &Entry) != 1) return 1;
   t[0] = Entry.track; s[0] = Entry.sector;
   for (int i = 0; i < 2; i++)
   {
      if (d64_block_read(&Disk, t[i], s[i], Block)) return 1;
      t[i + 1] = Block[0]; s[i + 1] = Block[1];
   }
   memcpy(Good, Image, sizeof Good);
   MemRead = Disk.read;
   Disk.read = ReadButOne;
   for (int i = 0; i < 3; i += 2)
   {
      BadTrack = t[i]; BadSector = s[i];
      int Failed = d64_validate(&Disk);
      printf("%s=%d,%d ", i ? "third" : "first", Failed, !memcmp(Good, Image, sizeof Good));
      memcpy(Image, Good, sizeof Good);
   }
   Disk.read = MemRead;
   memset(Errors, 1, sizeof Errors);
   Errors[d64_sector_offset(&Disk, t[2], s[2]) / D64_SECTOR] = 5;   // DOS error 23
   Disk.errtab = Errors;
   int Marked = d64_validate(&Disk);
   printf("marked=%d,%d ", Marked, !memcmp(Good, Image, sizeof Good));
   Disk.errtab = NULL;
   memcpy(Image, Good, sizeof Good);
   if (d64_block_read(&Disk, t[2], s[2], Block)) return 1;
   Block[0] = 255;
   if (d64_block_write(&Disk, t[2], s[2], Block)) return 1;
   printf("link=%d ", d64_validate(&Disk));

   if (Dnp ? BlankDnp(&Disk, Image, 3) : BlankImage(&Disk, D81 ? 819200 : 174848)) return 1;
   if (d64_rel_create(&Disk, "R", 100, &Rel) || d64_rel_extend(&Disk, &Rel, 40) || d64_rel_flush(&Disk, &Rel)) return 1;
   if (d64_find(&Disk, "R", &Entry) != 1) return 1;
   memcpy(Good, Image, sizeof Good);
   Disk.read = ReadButOne;
   BadTrack = Entry.ss_t; BadSector = Entry.ss_s;
   int Side = d64_validate(&Disk);
   printf("side=%d,%d\n", Side, !memcmp(Good, Image, sizeof Good));
   return 0;
}

#define GEOS_BORDER    0xAB
#define GEOS_SIGNATURE 0xAD
#define FREE_TRACK     3   // a sector none of the test's files is in, on every kind
#define FREE_SECTOR    5

// The first sector of a new two-sector chain
static int GeosChain(d64_t *Disk, uint8_t *Track, uint8_t *Sector)
{
   uint8_t Block[D64_SECTOR] = { 0 }, t = 0, s = 0;

   if (d64_alloc_next(Disk, &t, &s)) return 1;
   *Track = Block[0] = t; *Sector = Block[1] = s;
   if (d64_alloc_next(Disk, &Block[0], &Block[1])) return 1;
   if (d64_block_write(Disk, t, s, Block)) return 1;
   t = Block[0]; s = Block[1];
   Block[0] = 0; Block[1] = 0xFF;
   return d64_block_write(Disk, t, s, Block);
}

// A file whose entry has these bytes from 21 on, and data that would be a record's t/s if it were read as a VLIR index
static int LookAlike(d64_t *Disk, const char *Name, uint8_t Type, const uint8_t Bytes[4])
{
   const uint8_t Data[2] = { FREE_TRACK, FREE_SECTOR };
   uint8_t Block[D64_SECTOR];
   d64_entry_t Entry;

   if (Save(Disk, Name, Data, sizeof Data) || d64_find(Disk, Name, &Entry) != 1) return 1;
   if (d64_block_read(Disk, Entry.dir_t, Entry.dir_s, Block)) return 1;
   Block[Entry.dir_slot * 32 + 2] = Type;
   memcpy(Block + Entry.dir_slot * 32 + 21, Bytes, 4);
   return d64_block_write(Disk, Entry.dir_t, Entry.dir_s, Block);
}

// Files validate must take nothing more for than their chain, and a VLIR file whose index and info block are off the disk
static int LookAlikes(d64_t *Disk)
{
   const uint8_t Plain[4] = { FREE_TRACK, FREE_SECTOR, 1, 0 }, Sequential[4] = { 0, 0, 0, 7 }, Rel[4] = { 0, 0, 1, 7 };
   const uint8_t OffDisk[4] = { (uint8_t)(Disk->tracks + 1), 0, 1, 7 };
   uint8_t Block[D64_SECTOR];
   d64_entry_t Entry;

   if (LookAlike(Disk, "P", 0x82, Plain) || LookAlike(Disk, "Q", 0x83, Sequential) || LookAlike(Disk, "R", 0x84, Rel)) return 1;
   if (LookAlike(Disk, "O", 0x83, OffDisk) || d64_find(Disk, "O", &Entry) != 1) return 1;
   if (d64_block_free(Disk, Entry.track, Entry.sector) || d64_block_read(Disk, Entry.dir_t, Entry.dir_s, Block)) return 1;
   Block[Entry.dir_slot * 32 + 3] = 255;
   return d64_block_write(Disk, Entry.dir_t, Entry.dir_s, Block);
}

static int GeosSector(d64_t *Disk, const uint8_t *Block, uint8_t *Track, uint8_t *Sector)
{
   *Track = *Sector = 0;
   return d64_alloc_next(Disk, Track, Sector) || d64_block_write(Disk, *Track, *Sector, Block);
}

static int GeosEntry(d64_t *Disk, uint8_t *Entry, char Name, bool Vlir)
{
   uint8_t Info[D64_SECTOR] = { 2, 5 }, Block[D64_SECTOR] = { 0, 0xFF };   // bytes 0/1 of an info block are no link

   Entry[2] = 0x83;
   memset(Entry + 5, 0xA0, 16);
   Entry[5] = (uint8_t)Name;
   Entry[23] = Vlir; Entry[24] = 7;
   if (GeosSector(Disk, Info, &Entry[21], &Entry[22])) return 1;
   if (!Vlir) return GeosChain(Disk, &Entry[3], &Entry[4]);
   if (GeosChain(Disk, &Block[2], &Block[3]) || GeosChain(Disk, &Block[8], &Block[9])) return 1;
   Block[5] = Block[7] = 0xFF;   // two empty records between the used ones
   return GeosSector(Disk, Block, &Entry[3], &Entry[4]);
}

// Two GEOS files in the directory in use and one on its border sector
static int GeosDirectory(d64_t *Disk, uint8_t HeaderTrack, uint8_t HeaderSector)
{
   uint8_t Block[D64_SECTOR], Border[D64_SECTOR] = { 0, 0xFF }, BorderTrack, BorderSector;
   d64_entry_t Entry;

   for (int Vlir = 0; Vlir < 2; Vlir++)
   {
      const char Name[2] = { (char)('S' + Vlir), 0 };
      if (Save(Disk, Name, (const uint8_t *)"X", 1) || d64_find(Disk, Name, &Entry) != 1) return 1;
      if (d64_block_free(Disk, Entry.track, Entry.sector)) return 1;
      if (d64_block_read(Disk, Entry.dir_t, Entry.dir_s, Block)) return 1;
      if (GeosEntry(Disk, Block + Entry.dir_slot * 32, Name[0], Vlir)) return 1;
      if (d64_block_write(Disk, Entry.dir_t, Entry.dir_s, Block)) return 1;
   }
   if (GeosEntry(Disk, Border, 'B', true)) return 1;
   if (GeosSector(Disk, Border, &BorderTrack, &BorderSector)) return 1;
   if (d64_block_read(Disk, HeaderTrack, HeaderSector, Block)) return 1;   // after the allocation: a D64's header holds its BAM
   Block[GEOS_BORDER] = BorderTrack; Block[GEOS_BORDER + 1] = BorderSector;
   memcpy(Block + GEOS_SIGNATURE, "GEOS format v1.0", 16);
   return d64_block_write(Disk, HeaderTrack, HeaderSector, Block);
}

static int ValidateGeos(const char *Kind)
{
   static uint8_t Good[sizeof Image];
   const int Dnp = !strcmp(Kind, "dnp"), D81 = !strcmp(Kind, "d81");
   d64_t Disk;

   if (Dnp ? BlankDnp(&Disk, Image, 3) : BlankImage(&Disk, D81 ? 819200 : !strcmp(Kind, "d71") ? 349696 : 174848)) return 1;
   if (GeosDirectory(&Disk, Dnp ? 1 : D81 ? 40 : 18, Dnp ? 1 : 0)) return 1;
   if (Dnp && (d64_dir_make(&Disk, "SUB") || d64_dir_enter(&Disk, "SUB") || GeosDirectory(&Disk, Disk.hdr_t, Disk.hdr_s))) return 1;
   memcpy(Good, Image, sizeof Good);
   int Result = d64_validate(&Disk);
   printf("validate=%d bam=%d ", Result, !memcmp(Good, Image, sizeof Good));

   uint8_t Index[D64_SECTOR];
   d64_entry_t Entry;
   if (d64_find(&Disk, "T", &Entry) != 1 || d64_block_read(&Disk, Entry.track, Entry.sector, Index)) return 1;
   MemRead = Disk.read;
   Disk.read = ReadButOne;
   BadTrack = Index[8]; BadSector = Index[9];   // the fourth record
   Result = d64_validate(&Disk);
   printf("record=%d,%d ", Result, !memcmp(Good, Image, sizeof Good));

   if (Dnp ? BlankDnp(&Disk, Image, 3) : BlankImage(&Disk, D81 ? 819200 : !strcmp(Kind, "d71") ? 349696 : 174848)) return 1;
   if (LookAlikes(&Disk)) return 1;
   uint8_t *Header = Image + d64_sector_offset(&Disk, Dnp ? 1 : D81 ? 40 : 18, Dnp ? 1 : 0);
   Header[GEOS_BORDER] = FREE_TRACK; Header[GEOS_BORDER + 1] = FREE_SECTOR;   // and no signature
   memcpy(Good, Image, sizeof Good);
   Result = d64_validate(&Disk);
   printf("others=%d,%d ", Result, !memcmp(Good, Image, sizeof Good));

   Header[GEOS_BORDER] = 255;
   memcpy(Header + GEOS_SIGNATURE, "GEOS", 4);
   memcpy(Good, Image, sizeof Good);
   Result = d64_validate(&Disk);
   printf("offdisk=%d,%d\n", Result, !memcmp(Good, Image, sizeof Good));
   return 0;
}

int main(int argc, char **argv)
{
   if (argc == 3 && !strcmp(argv[1], "new")) return NewDisk(argv[2]);
   if (argc == 3 && !strcmp(argv[1], "size")) return SizeOf(argv[2], false);
   if (argc == 3 && !strcmp(argv[1], "exact")) return SizeOf(argv[2], true);
   if (argc == 2 && !strcmp(argv[1], "wrap")) return Wrap();
   if (argc == 4 && !strcmp(argv[1], "closefail")) return CloseFail(argv[2], atoi(argv[3]));
   if (argc == 3 && !strcmp(argv[1], "replace")) return Replace(argv[2]);
   if (argc == 3 && !strcmp(argv[1], "dir")) return Dir(argv[2]);
   if (argc == 2 && !strcmp(argv[1], "scratch40")) return Scratch40();
   if (argc == 3 && !strcmp(argv[1], "writefail")) return WriteFail(argv[2]);
   if (argc == 3 && !strcmp(argv[1], "partition")) return Partition(argv[2]);
   if (argc == 3 && !strcmp(argv[1], "validateread")) return ValidateRead(argv[2]);
   if (argc == 3 && !strcmp(argv[1], "validategeos")) return ValidateGeos(argv[2]);
   if (argc == 3 && !strcmp(argv[1], "growfail")) return GrowFail(argv[2]);
   if (argc == 3 && !strcmp(argv[1], "scratchfail")) return ScratchFail(argv[2]);
   if (argc == 3 && !strcmp(argv[1], "dnp")) return Dnp(argv[2]);
   return 2;
}
