// SPDX-License-Identifier: MIT
// Task Switching (Multi IO service, mioTaskSwitch): the parts with no Teensy dependencies, so tests/task_switch_harness.cpp builds
// them on the host. TaskSwitch.c runs them on the bus. docs/Task_Switching.md has the design.
//
// A freeze is the freezer cartridges' NMI sequence (CycleHndlr_RetroReplay, after Gideon's "safely freezing the C64"): /NMI is
// asserted on a read cycle, and the CPU's interrupt sequence is the only place it writes three times in a row (JSR and the
// read-modify-write instructions write twice). Those three writes are PCH, PCL and P, pushed at $0100+SP, so the bus gives the
// TR the return address, the flags and the stack pointer. Then /GAME goes low (Ultimax), and the vector and the stub below are
// read from the TR's ROMH image. The stub stores A, X, Y and the 6510 port, maps all RAM in ($01 bits 0-2 = %100) and spins
// on a byte of the image, so the TR can hold the CPU by DMA and read the 64 KB, then the IO registers in Ultimax, where IO
// is always mapped. A restore freezes whatever runs the same way, writes everything back by DMA, patches the stub's last
// instructions with the snapshot's registers and lets it run them: its RTI pulls the frame the snapshot's own freeze pushed,
// which is in the restored RAM, and Ultimax ends on the RTI's last stack read, before the CPU fetches from the restored PC.
//
// Registers the C64 can't read back are kept from the bus while the service runs (TS_ShadowWrite): the VIC's raster compare,
// the SID, the CIA timer latches, interrupt masks and TOD alarms. They start from what the KERNAL's IOINIT and the menu's PRG
// start leave (TS_ShadowDefaults), since the service starts after both.

#ifndef TASKSWITCHCORE_H
#define TASKSWITCHCORE_H

#include <stdint.h>
#include <string.h>

// ---- The stub -----------------------------------------------------------------------------------------------------------
// 256 bytes, mirrored over $E000-$FFFF (HIROM_Mask $00FF), so the vectors at $FFFA-$FFFF are its last six bytes. It never
// pushes: everything on the stack belongs to the program. The captures are stores to IO2 $DF3E/$DF3F, which nothing answers
// (IOServices.h leaves $3E-$3F free; with the REU they are repeats of its unused registers) and which the freeze snoop takes.
#define TS_StubSize      256
#define TS_StubMask      0x00FF
#define TS_StubCaptures  8          // writes the stub makes before it spins: A, X, Y, $00, $01, then the new $00 and $01, then Ready
#define TS_CapA          0
#define TS_CapX          1
#define TS_CapY          2
#define TS_CapDDR        3
#define TS_CapPort       4
#define TS_OfsLoop       0x24       // LDA TS_OfsGo / BEQ back: the spin
#define TS_OfsFinal      0x29       // LDX #sp ... RTI, patched by TS_StubPatchFinal
#define TS_OfsRTI        0x3A
#define TS_OfsGo         0xF0       // 0: spin, else run the final instructions

static inline void TS_StubBuild(uint8_t *Img)
{
   static const uint8_t Code[] =
   {
      0x8D, 0x3E, 0xDF,          // 00 STA $DF3E   A
      0x8E, 0x3E, 0xDF,          // 03 STX $DF3E   X
      0x8C, 0x3E, 0xDF,          // 06 STY $DF3E   Y
      0xA5, 0x00,                // 09 LDA $00
      0x8D, 0x3E, 0xDF,          // 0B STA $DF3E   DDR
      0xA5, 0x01,                // 0E LDA $01
      0x8D, 0x3E, 0xDF,          // 10 STA $DF3E   port
      0xA5, 0x00,                // 13 LDA $00
      0x09, 0x07,                // 15 ORA #$07    LORAM, HIRAM, CHAREN driven
      0x85, 0x00,                // 17 STA $00
      0xA5, 0x01,                // 19 LDA $01
      0x29, 0xF8,                // 1B AND #$F8
      0x09, 0x04,                // 1D ORA #$04    LORAM=HIRAM=0: RAM everywhere, for the DMA once Ultimax is off
      0x85, 0x01,                // 1F STA $01
      0x8D, 0x3F, 0xDF,          // 21 STA $DF3F   Ready
      0xAD, TS_OfsGo, 0xFF,      // 24 LDA $FFF0   (TS_OfsGo)
      0xF0, 0xFB,                // 27 BEQ $24
      0xA2, 0x00,                // 29 LDX #sp
      0x9A,                      // 2B TXS
      0xA9, 0x00,                // 2C LDA #ddr
      0x85, 0x00,                // 2E STA $00
      0xA9, 0x00,                // 30 LDA #port
      0x85, 0x01,                // 32 STA $01
      0xA9, 0x00,                // 34 LDA #a
      0xA2, 0x00,                // 36 LDX #x
      0xA0, 0x00,                // 38 LDY #y
      0x40,                      // 3A RTI
   };
   static_assert(sizeof Code == TS_OfsRTI + 1, "the stub's offsets match its code");
   memset(Img, 0xEA, TS_StubSize);   // NOP
   memcpy(Img, Code, sizeof Code);
   Img[TS_OfsGo] = 0;
   for (uint8_t v = 0xFA; v != 0; v += 2) { Img[v] = 0x00; Img[v + 1] = 0xE0; }   // NMI, RESET, IRQ/BRK: the start, at $E000
}

// ---- The snapshot -------------------------------------------------------------------------------------------------------
// A .TRS file: the header, the 64 KB of RAM, the colour RAM (low nibbles) and the IO block. Little-endian, packed.
#define TS_Magic         "TRSNAP"
#define TS_Version       1
#define TS_RAMOffset     64
#define TS_ColourOffset  (TS_RAMOffset + 65536)
#define TS_IOOffset      (TS_ColourOffset + 1024)

enum enumTSFlags   // TSSnapHeader.Flags
{
   tsfShadow      = 0x01,   // the write-only registers in the IO block came from the bus (the service ran from the program's start)
   tsfReentered   = 0x02,   // an IRQ took the vector before the NMI did; the frame is the IRQ's, which resumes into the IRQ again
   tsfDevices     = 0x04,   // Devices holds TDrive's device numbers (a snapshot from before it has zeros there)
};

#pragma pack(push, 1)
struct TSSnapHeader
{
   char     Magic[6];       // TS_Magic
   uint8_t  Version;        // TS_Version
   uint8_t  VidTODClks;     // wRegVid_TOD_Clks: PAL/NTSC, C128
   uint8_t  Flags;          // enumTSFlags
   uint8_t  A, X, Y;
   uint8_t  SP;             // after the freeze's three pushes: the frame is at $0101+SP..$0103+SP
   uint8_t  P;              // as pushed
   uint16_t PC;             // as pushed
   uint8_t  DDR, Port;      // the 6510's $00 and $01
   uint16_t IOSMask;        // the running Multi IO set, as IOS_Run gives it: the restore's launch runs it (TS_RestoreSet)
   uint16_t IOSCfg;         // its cfg (MIDI type, REU size and the rest)
   uint32_t Time;           // RTC seconds, local time
   char     Name[32];       // what the menu launched, 0-ended
   uint8_t  Devices[2];     // with tsfDevices: TDrive's SD and USB device numbers (eepAdTDriveSD/USB bits 0-4, 0 = automatic)
   uint8_t  Reserved[4];
};

struct TSCIAShadow
{
   uint8_t  LatchA[2];      // timer latches
   uint8_t  LatchB[2];
   uint8_t  ICRMask;        // the interrupt mask (bits 0-4)
   uint8_t  Alarm[4];       // TOD alarm tenths, seconds, minutes, hours
   uint8_t  CRB;            // the last write to CRB: its bit 7 decides whether TOD writes set the alarm
};

struct TSShadow             // the registers the C64 can't read back
{
   uint8_t  D011, D012;     // the last writes: bit 7 and $D012 are the raster compare
   uint8_t  SID[0x19];      // $D400-$D418
   TSCIAShadow CIA[2];
};

struct TSSnapIO
{
   uint8_t    VIC[0x2F];    // $D000-$D02E as read; $D01E/$D01F aren't (reading clears them)
   uint8_t    CIA[2][16];   // $DC00-$DC0F and $DD00-$DD0F as read; $0D isn't (reading acknowledges the interrupts)
   TSShadow   Shadow;
};
#pragma pack(pop)

static_assert(sizeof(TSSnapHeader) == TS_RAMOffset, "the header is 64 bytes");

#define TS_FileSize (TS_IOOffset + sizeof(TSSnapIO))

// ---- The shadow ---------------------------------------------------------------------------------------------------------
// What the KERNAL's IOINIT and CINT leave in the registers the shadow keeps (the menu runs both before it starts a PRG, and
// clears the SID): the VIC init table's $D011 $9B / $D012 $37, CIA1 timer A at the jiffy rate, CIA1's timer A interrupt on,
// every other latch at the $FFFF a reset leaves.
static inline void TS_ShadowDefaults(TSShadow *S, bool NTSC)
{
   memset(S, 0, sizeof *S);
   S->D011 = 0x9B;
   S->D012 = 0x37;
   for (int c = 0; c < 2; c++)
   {
      S->CIA[c].LatchA[0] = S->CIA[c].LatchA[1] = S->CIA[c].LatchB[0] = S->CIA[c].LatchB[1] = 0xFF;
      S->CIA[c].Alarm[3] = 0x01;   // 1 AM, a 6526's alarm after reset (hours register $01)
   }
   S->CIA[0].LatchA[0] = NTSC ? 0x95 : 0x25;   // $4295 NTSC, $4025 PAL
   S->CIA[0].LatchA[1] = NTSC ? 0x42 : 0x40;
   S->CIA[0].ICRMask = 0x01;
}

// One CPU write into $D000-$DFFF, folded onto the chips' mirrors: the VIC every $40, the SID every $20, the CIAs every $10.
static inline void TS_ShadowWrite(TSShadow *S, uint16_t Address, uint8_t Data)
{
   switch ((Address >> 8) & 0x0F)
   {
      case 0x0: case 0x1: case 0x2: case 0x3:
      {
         const uint8_t r = Address & 0x3F;
         if (r == 0x11) S->D011 = Data;
         else if (r == 0x12) S->D012 = Data;
         break;
      }
      case 0x4: case 0x5: case 0x6: case 0x7:
      {
         const uint8_t r = Address & 0x1F;
         if (r < sizeof S->SID) S->SID[r] = Data;
         break;
      }
      case 0xC: case 0xD:
      {
         TSCIAShadow &C = S->CIA[((Address >> 8) & 0x0F) - 0xC];
         const uint8_t r = Address & 0x0F;
         switch (r)
         {
            case 0x4: case 0x5: C.LatchA[r - 0x4] = Data; break;
            case 0x6: case 0x7: C.LatchB[r - 0x6] = Data; break;
            case 0x8: case 0x9: case 0xA: case 0xB: if (C.CRB & 0x80) C.Alarm[r - 0x8] = Data; break;
            case 0xD: if (Data & 0x80) C.ICRMask |= Data & 0x1F; else C.ICRMask &= ~Data & 0x1F; break;
            case 0xF: C.CRB = Data; break;
         }
         break;
      }
   }
}

// ---- The freeze -----------------------------------------------------------------------------------------------------------
// The bus side of a freeze or restore, one call per cycle (TS_FreezeSnoop): what to drive and what to keep. The ISR wrapper reads
// the data bus only where TS_NeedsData says so, and does the actions.
enum enumTSPhase
{
   tspIdle = 0,
   tspWaitRead,    // armed: assert /NMI on the next read
   tspPushes,      // count writes in a row; the third is P, and Ultimax goes on after it
   tspStub,        // the stub runs from ROMH: its writes are the captures
   tspReady,       // the stub spins: the TR may hold the CPU
   tspFinal,       // restore: the stub runs its patched end; watch for the RTI
   tspRTI,         // count the RTI's stack reads; Ultimax goes off on the fourth
   tspDone,
};

enum enumTSAction
{
   tsaNMIOn    = 0x01,
   tsaNMIOff   = 0x02,
   tsaGameOn   = 0x04,   // Ultimax: /GAME low, /EXROM high
   tsaGameOff  = 0x08,
   tsaTake     = 0x10,   // the cycle is the stub's capture: no handler answers it
   tsaChain    = 0x20,   // the program still runs: pass the cycle to the snoop that was there before the freeze
   tsaDone     = 0x40,   // the restored program runs: put that snoop back
};

struct TSFreeze
{
   uint8_t  Phase;          // enumTSPhase
   uint8_t  Run;            // writes in a row
   uint8_t  Push[3];        // the last writes in a row, oldest first
   uint16_t PushAddr[3];
   uint8_t  Frame[3];       // the interrupt's pushes: PCH, PCL, P
   uint8_t  FrameSP;        // SP after them
   uint8_t  Cap[TS_StubCaptures];
   uint8_t  NumCap;
   uint8_t  Reentered;      // a second interrupt sequence ran in the stub (tsfReentered)
};

static inline bool TS_NeedsData(const TSFreeze *F, bool R_Wn)
{
   return !R_Wn && (F->Phase == tspPushes || F->Phase == tspStub);
}

static inline uint8_t TS_FreezeStep(TSFreeze *F, uint16_t Address, bool R_Wn, uint8_t Data)
{
   switch (F->Phase)
   {
      case tspWaitRead:
         if (!R_Wn) return tsaChain;
         F->Phase = tspPushes;
         F->Run = 0;
         return tsaNMIOn | tsaChain;

      case tspPushes:
         if (R_Wn) { F->Run = 0; return tsaChain; }
         F->Push[F->Run] = Data;
         F->PushAddr[F->Run] = Address;
         if (++F->Run < 3) return tsaChain;
         F->Frame[0] = F->Push[0]; F->Frame[1] = F->Push[1]; F->Frame[2] = F->Push[2];   // no library call on the PHI2 path
         F->FrameSP = (uint8_t)(F->PushAddr[2] - 1);
         F->Phase = tspStub;
         F->Run = 0;
         F->NumCap = 0;
         return tsaNMIOff | tsaGameOn;   // still a stack write, to RAM in either mapping

      case tspStub:
         if (R_Wn) { F->Run = 0; return 0; }
         if (++F->Run == 3)
         {  // an interrupt sequence in the stub (an IRQ took the vector, then the NMI came after the stub's first store): the
            // stub starts again with the same A, X and Y, and the frame stays the first one
            F->Reentered = 1;
            F->Run = 0;
            F->NumCap = 0;
            return tsaTake;
         }
         if (F->NumCap < TS_StubCaptures) F->Cap[F->NumCap++] = Data;
         if (F->NumCap == TS_StubCaptures) F->Phase = tspReady;
         return tsaTake;

      case tspFinal:
         if (R_Wn && (Address & 0xE000) == 0xE000 && (Address & TS_StubMask) == TS_OfsRTI) { F->Phase = tspRTI; F->Run = 0; }
         return 0;

      case tspRTI:
         if (!R_Wn || (Address & 0xFF00) != 0x0100) return 0;
         if (++F->Run < 4) return 0;   // the dummy read, then P, PCL, PCH
         F->Phase = tspDone;
         return tsaGameOff | tsaDone;

      default:   // tspReady (held or spinning), tspDone, tspIdle
         return 0;
   }
}

static inline void TS_StubPatchFinal(uint8_t *Img, const TSSnapHeader *H)
{
   Img[TS_OfsFinal + 0x1] = H->SP;
   Img[TS_OfsFinal + 0x4] = H->DDR;
   Img[TS_OfsFinal + 0x8] = H->Port;
   Img[TS_OfsFinal + 0xC] = H->A;
   Img[TS_OfsFinal + 0xE] = H->X;
   Img[TS_OfsFinal + 0x10] = H->Y;
}

// The header's CPU part from a completed freeze
static inline void TS_HeaderFromFreeze(TSSnapHeader *H, const TSFreeze *F)
{
   H->PC = (uint16_t)((F->Frame[0] << 8) | F->Frame[1]);
   H->P = F->Frame[2];
   H->SP = F->FrameSP;
   H->A = F->Cap[TS_CapA];
   H->X = F->Cap[TS_CapX];
   H->Y = F->Cap[TS_CapY];
   H->DDR = F->Cap[TS_CapDDR];
   H->Port = F->Cap[TS_CapPort];
   if (F->Reentered) H->Flags |= tsfReentered;
}

// ---- Putting the IO back ------------------------------------------------------------------------------------------------
// The writes a restore makes into IO (in Ultimax, by DMA, with the CPU held), in order, to Put(Address, Value). Colour RAM goes
// separately. Timers: the counter as read goes in as the latch and is force-loaded with the timer stopped, then the real latch
// goes in, so the next underflow reloads what the program set. TOD: hours first (that stops the clock until tenths are written);
// a 6526 flips AM/PM when hours are written as 12, so 12 goes in with the flag inverted (CLAUDE.md, checked against VICE). The
// interrupt masks and the control registers, which start the timers, go last.
typedef void (*TSPutFn)(uint16_t Address, uint8_t Value, void *Ctx);

static inline uint8_t TS_TODHours(uint8_t Hours) { return ((Hours & 0x1F) == 0x12) ? (uint8_t)(Hours ^ 0x80) : Hours; }

static inline void TS_IORestore(const TSSnapIO *IO, TSPutFn Put, void *Ctx)
{
   const TSShadow &S = IO->Shadow;
   for (uint8_t r = 0; r <= 0x10; r++) Put(0xD000 + r, IO->VIC[r], Ctx);             // sprite positions
   Put(0xD011, (uint8_t)((IO->VIC[0x11] & 0x7F) | (S.D011 & 0x80)), Ctx);
   Put(0xD012, S.D012, Ctx);
   for (uint8_t r = 0x15; r <= 0x18; r++) Put(0xD000 + r, IO->VIC[r], Ctx);
   Put(0xD019, 0xFF, Ctx);                                                              // nothing pending from before the restore
   for (uint8_t r = 0x1A; r <= 0x1D; r++) Put(0xD000 + r, IO->VIC[r], Ctx);
   for (uint8_t r = 0x20; r <= 0x2E; r++) Put(0xD000 + r, IO->VIC[r], Ctx);
   for (uint8_t r = 0; r < sizeof S.SID; r++) Put(0xD400 + r, S.SID[r], Ctx);

   for (uint8_t c = 0; c < 2; c++)
   {
      const uint16_t B = c ? 0xDD00 : 0xDC00;
      const TSCIAShadow &R = S.CIA[c];
      const uint8_t *Reg = IO->CIA[c];
      Put(B + 0xE, 0x00, Ctx);
      Put(B + 0xF, 0x00, Ctx);
      Put(B + 0xD, 0x7F, Ctx);
      Put(B + 0x4, Reg[0x4], Ctx); Put(B + 0x5, Reg[0x5], Ctx);
      Put(B + 0x6, Reg[0x6], Ctx); Put(B + 0x7, Reg[0x7], Ctx);
      Put(B + 0xE, 0x10, Ctx);                                                          // force load, stopped
      Put(B + 0xF, 0x10, Ctx);
      Put(B + 0x4, R.LatchA[0], Ctx); Put(B + 0x5, R.LatchA[1], Ctx);
      Put(B + 0x6, R.LatchB[0], Ctx); Put(B + 0x7, R.LatchB[1], Ctx);
      Put(B + 0x2, Reg[0x2], Ctx); Put(B + 0x3, Reg[0x3], Ctx);                        // DDRs, then the ports
      Put(B + 0x0, Reg[0x0], Ctx); Put(B + 0x1, Reg[0x1], Ctx);
      Put(B + 0xF, 0x80, Ctx);                                                          // TOD writes set the alarm
      Put(B + 0xB, TS_TODHours(R.Alarm[3]), Ctx);
      Put(B + 0xA, R.Alarm[2], Ctx); Put(B + 0x9, R.Alarm[1], Ctx); Put(B + 0x8, R.Alarm[0], Ctx);
      Put(B + 0xF, 0x00, Ctx);                                                          // TOD writes set the clock
      Put(B + 0xB, TS_TODHours(Reg[0xB]), Ctx);
      Put(B + 0xA, Reg[0xA], Ctx); Put(B + 0x9, Reg[0x9], Ctx); Put(B + 0x8, Reg[0x8], Ctx);
      Put(B + 0xC, Reg[0xC], Ctx);
      Put(B + 0xD, (uint8_t)(0x80 | (R.ICRMask & 0x1F)), Ctx);
      Put(B + 0xE, (uint8_t)(Reg[0xE] & ~0x10), Ctx);
      Put(B + 0xF, (uint8_t)(Reg[0xF] & ~0x10), Ctx);
   }
}

// A name for the snapshot file from what the menu launched: letters, digits and spaces, other characters dropped, at most
// MaxLen characters, "Snapshot" if nothing is left.
static inline void TS_FileStem(char *Out, const char *Name, uint8_t MaxLen)
{
   uint8_t n = 0;
   for (; *Name && n < MaxLen; Name++)
   {
      char ch = *Name;
      if (ch == '.') break;   // an extension
      if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_') Out[n++] = ch;
      else if (ch == ' ' && n && Out[n - 1] != ' ') Out[n++] = ' ';
   }
   while (n && Out[n - 1] == ' ') n--;
   if (n == 0) { strcpy(Out, "Snapshot"); return; }
   Out[n] = 0;
}

#endif // TASKSWITCHCORE_H
