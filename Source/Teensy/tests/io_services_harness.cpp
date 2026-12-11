// SPDX-License-Identifier: MIT
// io_services_harness: the Special IO service sets of IO_Handlers/IOServices.h with the real Menu_Regs.h, built once with the
// TR+ flags (-DTRPLUS) and once without (the TR). Commands from stdin, one a line; handlers by enum name, masks as numbers:
//   sets               for each mask 0..7: "MASK HANDLER collides|fits available|-"
//   toggle IOH BIT     the Special IO after wRegIOServices is written with BIT while IOH is selected
//   step OLD NEW       rwRegNextIOHndlr after the settings page writes NEW over OLD (a/A writes OLD+1 / OLD-1)
//   up IOH / down IOH  shorthand for step IOH IOH+1 / IOH-1
//   list               the a/A list from IOH_None, stepping up until it wraps
//   describe IOH       the rsstIOServices string, in quotes
//   launch PREF PROG   the set a menu program paired with PROG runs with under default PREF (IOS_LaunchMask), as a handler
//   claims             "SERVICE PAGE LO HI hard|mirror" for each line of the IO map
#include <cstdint>
#include <cstdio>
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
   N(IOH_None), N(IOH_Swiftlink), N(IOH_MIDI_Datel), N(IOH_Debug), N(IOH_GeoRAM), N(IOH_USBMouse),
#ifdef TRPLUS
   N(IOH_REU), N(IOH_KernalReplace), N(IOH_REU_TRPage), N(IOH_TDrive), N(IOH_TDriveSwift), N(IOH_TDriveSwiftREU),
   N(IOH_TDriveREU), N(IOH_Swiftlink_REU),
#endif
   N(IOH_TDriveAgent), N(IOH_TeensyROM), N(IOH_EasyFlash),
#undef N
};

static const char *NameOf(int Id)
{
   if (Id == IOS_NoHandler) return "none";
   for (const Named &n : Names) if (n.Id == Id) return n.Name;
   static char Buf[16];
   snprintf(Buf, sizeof Buf, "#%d", Id);
   return Buf;
}

static int IdOf(const char *Name)
{
   for (const Named &n : Names) if (!strcmp(n.Name, Name)) return n.Id;
   fprintf(stderr, "unknown handler %s\n", Name);
   return -1;
}

static const char *ServiceName(uint8_t Bit)
{
   for (const stcIOSService &s : IOSServices) if (s.Bit == Bit) return s.Label;
   return "?";
}

int main()
{
   char Line[128], A[48], B[48];
   while (fgets(Line, sizeof Line, stdin))
   {
      char Cmd[16] = "";
      A[0] = B[0] = 0;
      if (sscanf(Line, "%15s %47s %47s", Cmd, A, B) < 1) continue;
      std::string c = Cmd;
      if (c == "sets")
      {
         for (uint8_t m = 0; m <= IOS_AllServices; m++)
            printf("%u %s %s %s\n", m, NameOf(IOSHandler[m]), IOS_Collides(m) ? "collides" : "fits",
                   IOS_Available(m) ? "available" : "-");
      }
      else if (c == "toggle") printf("%s\n", NameOf(IOS_Toggle(IdOf(A), (uint8_t)strtoul(B, nullptr, 0))));
      else if (c == "step") printf("%s\n", NameOf(IOS_Step(IdOf(A), (uint8_t)IdOf(B), LastSelectableIOH)));
      else if (c == "up") printf("%s\n", NameOf(IOS_Step(IdOf(A), (uint8_t)(IdOf(A) + 1), LastSelectableIOH)));
      else if (c == "down") printf("%s\n", NameOf(IOS_Step(IdOf(A), (uint8_t)(IdOf(A) - 1), LastSelectableIOH)));
      else if (c == "list")
      {
         uint8_t ioh = IOH_None;
         do { printf("%s\n", NameOf(ioh)); ioh = IOS_Step(ioh, (uint8_t)(ioh + 1), LastSelectableIOH); } while (ioh != IOH_None);
      }
      else if (c == "describe")
      {
         char Buf[40];
         printf("\"%s\"\n", IOS_Describe(Buf, IdOf(A)));
      }
      else if (c == "launch")
      {
         uint8_t Mask = IOS_LaunchMask(IOS_MaskOf(IdOf(A)), IOS_MaskOf(IdOf(B)));
         printf("%s\n", IOS_Available(Mask) ? NameOf(IOSHandler[Mask]) : "none");
      }
      else if (c == "claims")
      {
         for (const stcIOSClaim &cl : IOSClaims)
            printf("%s IO%u %u %u %s\n", ServiceName(cl.Service), cl.Page, cl.Lo, cl.Hi, cl.Mirror ? "mirror" : "hard");
      }
      else { fprintf(stderr, "unknown command %s\n", Cmd); return 1; }
   }
   return 0;
}
