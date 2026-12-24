// SPDX-License-Identifier: MIT
// cbm_float_harness: reads "ROUTINE A X Y P ZP [BYTES]" lines from stdin. ROUTINE is one of the
// names in Routines; A to P are two hex digits each and ZP the whole zero page as 512 hex digits.
// BYTES, in hex, is the five bytes at A/Y for fadd, fsub, fmult and fdiv, and the text from
// TXTPTR on for fin. For poly1, poly2, log, sin and cos it is memory as "AAAA:HEX" regions,
// apart by spaces, the rest of memory being zeros. Runs that routine's port on each and prints "RESULT SET A X Y P ZP USED" in
// the same format, RESULT being "done", "native" or "more", SET the 4-digit hex mask of what the
// call determined, and USED how many text bytes fin read. finmemo is fin through CbmFinMemoized,
// with one memo kept from line to line; its lines end " 1" when the memo answered, " 0" when FIN
// ran. Each result is flushed as it is printed, so a script can drive it a line at a time.
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "../BasicAccel/CbmFloat.h"

enum Kind { ZeroPage, Operand, Text, Memory };

static uint8_t Mem[0x10000];

static bool PeekMem(uint16_t Addr, uint8_t *Value)
{
   *Value = Mem[Addr];
   return true;
}

static const struct {
   const char *Name;
   enum Kind Kind;
   CbmFloatResult (*Run)(CbmCpu *);
   CbmFloatResult (*RunOperand)(CbmCpu *, const uint8_t[5]);
} Routines[] = {
   { "faddt", ZeroPage, CbmFAddT, NULL }, { "fsubt", ZeroPage, CbmFSubT, NULL },
   { "fmultt", ZeroPage, CbmFMultT, NULL }, { "fdivt", ZeroPage, CbmFDivT, NULL },
   { "fadd", Operand, NULL, CbmFAdd }, { "fsub", Operand, NULL, CbmFSub },
   { "fmult", Operand, NULL, CbmFMult }, { "fdiv", Operand, NULL, CbmFDiv },
   { "fin", Text, NULL, NULL }, { "finmemo", Text, NULL, NULL },
   { "qint", ZeroPage, CbmQint, NULL }, { "ayint", ZeroPage, CbmAyint, NULL },
   { "poly1", Memory, CbmPoly1, NULL }, { "poly2", Memory, CbmPoly2, NULL },
   { "log", Memory, CbmLog, NULL }, { "sin", Memory, CbmSin, NULL }, { "cos", Memory, CbmCos, NULL },
};

static int Hex(const char *s, uint8_t *Out, size_t Count)
{
   for (size_t i = 0; i < Count; i++)
   {
      unsigned v;
      if (sscanf(s + 2 * i, "%2x", &v) != 1) return 0;
      Out[i] = (uint8_t)v;
   }
   return 1;
}

// "AAAA:HEX AAAA:HEX ..." into Mem, cleared first
static int Regions(const char *s)
{
   memset(Mem, 0, sizeof Mem);
   for (;;)
   {
      s += strspn(s, " ");
      if (!*s || *s == '\r' || *s == '\n') return 1;
      unsigned At;
      if (sscanf(s, "%4x", &At) != 1 || s[4] != ':') return 0;
      s += 5;
      const size_t Len = strcspn(s, " \r\n") / 2;
      for (size_t i = 0; i < Len; i++)
         if (!Hex(s + 2 * i, &Mem[(At + i) & 0xffff], 1)) return 0;
      s += 2 * Len;
   }
}

static void PrintHex(const uint8_t *Data, size_t Count)
{
   for (size_t i = 0; i < Count; i++) printf("%02x", Data[i]);
}

int main(void)
{
   static char Line[1 << 16];
   static uint8_t Bytes[1024];
   static CbmFinMemo Memo;
   while (fgets(Line, sizeof Line, stdin))
   {
      int R = -1;
      const char *Args = strchr(Line, ' ');
      for (size_t i = 0; Args && i < sizeof Routines / sizeof Routines[0]; i++)
         if ((size_t)(Args - Line) == strlen(Routines[i].Name) && strncmp(Line, Routines[i].Name, Args - Line) == 0)
            R = (int)i;
      CbmCpu Cpu;
      uint8_t Regs[4];
      if (R < 0 || strlen(++Args) < 4 * 3 + 512 || !Hex(Args, &Regs[0], 1) || !Hex(Args + 3, &Regs[1], 1) ||
          !Hex(Args + 6, &Regs[2], 1) || !Hex(Args + 9, &Regs[3], 1) || !Hex(Args + 12, Cpu.Zp, 256))
      {
         fprintf(stderr, "bad line: %s", Line);
         return 2;
      }
      Cpu.A = Regs[0]; Cpu.X = Regs[1]; Cpu.Y = Regs[2]; Cpu.P = Regs[3];
      Cpu.Peek = PeekMem;
      size_t Len = 0;
      if (Routines[R].Kind == Memory && !Regions(Args + 12 + 512))
      {
         fprintf(stderr, "bad regions: %s", Line);
         return 2;
      }
      if (Routines[R].Kind == Operand || Routines[R].Kind == Text)
      {
         const char *Hexes = Args + 12 + 512 + 1;
         Len = strcspn(Hexes, " \r\n") / 2;
         if (Hexes[-1] != ' ' || Len > sizeof Bytes || !Hex(Hexes, Bytes, Len) || (Routines[R].Kind == Operand && Len != 5))
         {
            fprintf(stderr, "bad bytes: %s", Line);
            return 2;
         }
      }
      CbmText Text = { Bytes, (unsigned)Len, 0 };
      CbmFloatResult Result;
      const int Memoized = strcmp(Routines[R].Name, "finmemo") == 0;
      const uint32_t Hits = Memo.Hits;
      switch (Routines[R].Kind)
      {
         case ZeroPage:
         case Memory: Result = Routines[R].Run(&Cpu); break;
         case Operand: Result = Routines[R].RunOperand(&Cpu, Bytes); break;
         default: Result = Memoized ? CbmFinMemoized(&Cpu, &Text, &Memo) : CbmFin(&Cpu, &Text); break;
      }
      printf("%s %04x %02x %02x %02x %02x ", Result == CbmFloat_Done ? "done" : Result == CbmFloat_Native ? "native" : "more",
             Cpu.Set, Cpu.A, Cpu.X, Cpu.Y, Cpu.P);
      PrintHex(Cpu.Zp, 256);
      printf(" %u", Text.Used);
      if (Memoized) printf(" %d", Memo.Hits != Hits);
      printf("\n");
      fflush(stdout);
   }
   return 0;
}
