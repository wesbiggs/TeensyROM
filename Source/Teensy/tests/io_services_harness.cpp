// SPDX-License-Identifier: MIT
// io_services_harness: the Multi IO service sets of IO_Handlers/IOServices.h with the real Menu_Regs.h, built once with the
// TR+ flags (-DTRPLUS) and once without (the TR). Commands from stdin, one a line; masks and types as numbers, handlers by name:
//   board                  IOS_BoardBits
//   fits MASK TYPE         "fits" or "no" (TYPE: the MIDI type, miocMIDIDatel..miocMIDINamesoftIRQ)
//   fitting TYPE           every mask 0..255 that fits with TYPE, space separated
//   toggle MASK TYPE BIT   the set after wRegMultiIOToggle is written with BIT
//   midinext MASK TYPE     the MIDI type after wRegMultiIOMIDINext is written
//   map MASK TYPE          "IO1|IO2 LO HI SERVICE" for each run of registers one service answers
//   describe MASK TYPE     the rsstMultiIO fields, each in quotes, space separated
//   list                   the a/A list from IOH_None, stepping up until it wraps
//   step OLD NEW           rwRegNextIOHndlr after the settings page writes NEW over OLD
//   maskof IOH             "MASK TYPE" the set a single or older TDrive handler runs (TYPE only changes for a MIDI one)
//   launch DEFMASK PROG    the set a menu program paired with PROG runs with under the default set DEFMASK, and "fits" or "no"
//   describesize           IOS_DescribeSize
//   saved RAWMASK RAWCFG   "MASK TYPE" the set and MIDI type that saved EEPROM bytes run (IOS_SavedMask, IOS_SavedCfg)
//   migrate IOH MASK       "IOH MASK" the Special IO and set an older build's saved IOH (a number) moves to (IOS_MigrateIOH)
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef TRPLUS
   #define Fab04_REU
   #define Fab04_KernalReplace
   #define Fab04_TDrive
   #define Fab04_Freezers
#endif
#define TDrive_Agent

#include "../MinimalBoot/Common/Menu_Regs.h"
#include "../MinimalBoot/Common/IO_Handlers/IOServices.h"

struct Named { const char *Name; int Id; };
static const Named Names[] =
{
#define N(x) { #x, x }
   N(IOH_None), N(IOH_Swiftlink), N(IOH_MIDI_Datel), N(IOH_MIDI_Sequential), N(IOH_MIDI_Passport), N(IOH_MIDI_NamesoftIRQ),
   N(IOH_Debug), N(IOH_GeoRAM), N(IOH_USBMouse),
#ifdef TRPLUS
   N(IOH_REU), N(IOH_KernalReplace), N(IOH_REU_TRPage), N(IOH_TDrive),
#endif
   N(IOH_TDriveAgent), N(IOH_MultiIO), N(IOH_TeensyROM), N(IOH_EasyFlash),
#undef N
};

static const char *NameOf(int Id)
{
   for (const Named &n : Names) if (n.Id == Id) return n.Name;
   static char Buf[16];
   snprintf(Buf, sizeof Buf, "#%d", Id);
   return Buf;
}

static int IdOf(const char *Name)
{
   for (const Named &n : Names) if (!strcmp(n.Name, Name)) return n.Id;
   fprintf(stderr, "unknown handler %s\n", Name);
   exit(1);
}

static uint8_t Num(const char *s) { return (uint8_t)strtoul(s, nullptr, 0); }

static void PrintRuns(const char *Page, const uint8_t *Own)
{
   uint16_t a = 0;
   while (a < 256)
   {
      const uint8_t s = Own[a];
      uint16_t e = a;
      while (e + 1 < 256 && Own[e + 1] == s) e++;
      if (s != IOS_Free) printf("%s %u %u %s\n", Page, a, e, IOSServices[s].Label);
      a = e + 1;
   }
}

int main()
{
   char Line[128], A[48], B[48], C[48];
   while (fgets(Line, sizeof Line, stdin))
   {
      char Cmd[16] = "";
      A[0] = B[0] = C[0] = 0;
      if (sscanf(Line, "%15s %47s %47s %47s", Cmd, A, B, C) < 1) continue;
      std::string c = Cmd;
      if (c == "board") printf("%u\n", IOS_BoardBits);
      else if (c == "fits") printf("%s\n", IOS_Fits(Num(A), Num(B)) ? "fits" : "no");
      else if (c == "fitting")
      {
         std::string Out;
         for (uint16_t m = 0; m < 256; m++)
            if (IOS_Fits((uint8_t)m, Num(A))) { if (!Out.empty()) Out += ' '; Out += std::to_string(m); }
         printf("%s\n", Out.c_str());
      }
      else if (c == "toggle") printf("%u\n", IOS_Toggle(Num(A), Num(B), Num(C)));
      else if (c == "midinext") printf("%u\n", IOS_NextMIDIType(Num(A), Num(B)));
      else if (c == "map")
      {
         uint8_t Own1[256], Own2[256];
         IOS_Map(Num(A), Num(B), Own1, Own2);
         PrintRuns("IO1", Own1);
         PrintRuns("IO2", Own2);
      }
      else if (c == "describe")
      {
         char Buf[IOS_DescribeSize];
         IOS_Describe(Buf, Num(A), Num(B));
         const char *p = Buf;
         for (uint8_t f = 0; f <= IOS_NumServices; f++) { printf(f ? " \"%s\"" : "\"%s\"", p); p += strlen(p) + 1; }
         printf(" %d\n", (int)(p - Buf));
      }
      else if (c == "list")
      {
         uint8_t ioh = IOH_None;
         do { printf("%s\n", NameOf(ioh)); ioh = IOS_Step(ioh, (uint8_t)(ioh + 1), LastSelectableIOH); } while (ioh != IOH_None);
      }
      else if (c == "step") printf("%s\n", NameOf(IOS_Step((uint8_t)IdOf(A), (uint8_t)IdOf(B), LastSelectableIOH)));
      else if (c == "maskof")
      {
         uint8_t Cfg = 0;
         const uint8_t Mask = IOS_MaskOf((uint8_t)IdOf(A), &Cfg);
         printf("%u %u\n", Mask, Cfg);
      }
      else if (c == "launch")
      {
         uint8_t Cfg = 0;
         const uint8_t Mask = IOS_LaunchMask(Num(A), IOS_MaskOf((uint8_t)IdOf(B), &Cfg));
         printf("%u %s\n", Mask, IOS_Fits(Mask, Cfg) ? "fits" : "no");
      }
      else if (c == "describesize") printf("%d\n", (int)IOS_DescribeSize);
      else if (c == "saved")
      {
         const uint8_t Cfg = IOS_SavedCfg(Num(B));
         printf("%u %u\n", IOS_SavedMask(Num(A), Cfg), Cfg);
      }
      else if (c == "migrate")
      {
         uint8_t Mask = 0;
         const uint8_t Ioh = IOS_MigrateIOH(Num(A), Num(B), &Mask);
         printf("%s %u\n", NameOf(Ioh), Mask);
      }
      else { fprintf(stderr, "unknown command %s\n", Cmd); return 1; }
   }
   return 0;
}
