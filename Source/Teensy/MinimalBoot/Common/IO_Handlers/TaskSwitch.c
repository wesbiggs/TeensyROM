// SPDX-License-Identifier: MIT
// Task Switching, a Multi IO service (mioTaskSwitch, TR+ only): with it in the set, the TR button saves a snapshot of the running
// program to SD:/Snapshots before the menu comes back, and a snapshot file (.TRS) launched from the menu puts the program back
// where it was. The freeze, the stub the CPU runs while frozen, the file layout and the write-only register shadow are in
// TaskSwitchCore.h; docs/Task_Switching.md has the design and the limits.
//
// What runs when:
// - While the service is in the running set (TS_Start from InitHndlr_MultiIO, TS_Stop from SetUpMainMenuROM): the late snoop
//   keeps the registers the C64 can't read back (TS_LateSnoop). Nothing else.
// - On the TR button (TS_ButtonSnapshot, from loop() before SetUpMainMenuROM): the freeze snoop takes fBusSnoop and the ROMH image
//   until the stub spins, then the CPU is held by DMA while the RAM and IO go to the file, then the C64 is held in reset and the
//   menu path carries on as for any button press.
// - On a .TRS launch (TS_PrepareRestore, from HandleExecution): the menu starts a small loader PRG instead, through the usual PRG
//   path, so the IO handler, its bus snoop (TDrive KERNAL, Kernal Replace) and TDrive's mount are what any launch sets up. Once
//   the handler swap is done (TS_Poll, from loop() while a restore waits), the loader is frozen like any program, the snapshot is
//   written over it and the stub runs the snapshot's last instructions. That launch runs the snapshot's Special IO settings, not
//   the menu's: Multi IO with the set and cfg it ran (TS_RestoreSet, read by TDriveSwift_Remap) and TDrive's device numbers
//   (TS_RestoreDevices, read by TD_LoadDevices), even with Special IO Off. Nothing goes to the EEPROM; back in the menu
//   (MultiIOLoadSaved) the saved settings run again.
// Included from IOHandlers.h after IOH_KernalReplace.c and IOH_TeensyROM.c (HIRAM_State, HandshakeSnoop), before IOH_MultiIO.c.

#include "TaskSwitchCore.h"

extern uint16_t HIROM_Mask;
extern uint8_t CurrentIOHandler;

#define TS_Dir         "/Snapshots"
#define TS_FreezemS    100     // the stub spins within a frame of the NMI; a program that holds /NMI low never gets there
#define TS_ChunkSize   4096
#define TS_RestoreWaitmS 20000 // from the .TRS launch to the loader's handler swap: the menu's PRG start, TDrive's probe included
#define TS_SettlemS    150     // after the swap: the loader's RUN reaches its SEI / JMP

static uint8_t   TS_Stub[TS_StubSize];          // the ROMH image while frozen: read in the PHI2 window, so DTCM like KernalBin
static TSShadow  TS_Shadow;
static TSFreeze  TS_F;
static bool    (*TS_Held)(uint16_t Address, bool R_Wn) = NULL;   // fBusSnoop before the freeze
static const unsigned char *TS_SavedHIROM = NULL;
static uint16_t  TS_SavedHIROMMask = 0x1fff;
static bool      TS_Running = false;            // the service is in the running set
static bool      TS_Armed = false;              // TS_Freeze has the bus snoop and the ROMH image until TS_EndFreeze or a restore ends
char             TS_LaunchName[sizeof(((TSSnapHeader*)0)->Name)] = "";   // HandleExecution / TS_PrepareRestore

enum enumTSRestore
{
   tsrIdle = 0,
   tsrWaitSwap,     // the menu is starting the loader
   tsrSwapping,     // the handshake owns fBusSnoop
   tsrSettle,
};
static uint8_t   TS_RestoreState = tsrIdle;
static uint32_t  TS_RestoreAt;
static FS       *TS_RestoreFS = NULL;
static char      TS_RestorePath[MaxNamePathLength];
static bool      TS_SetPending = false;         // from TS_PrepareRestore until the menu is back: the launch runs the snapshot's settings
static IOSMask   TS_SetMask = 0;                // its running Multi IO set
static IOSCfg    TS_SetCfg = 0;
static bool      TS_SetHasDevices = false;      // a snapshot from before tsfDevices: TDrive's numbers stay as the EEPROM has them
static uint8_t   TS_SetDevices[2];

// A BASIC line, 10 SYS 2061, then SEI and a jump to itself: something to freeze once the menu has started it like any PRG
static const uint8_t TS_Loader[] PROGMEM =
{
   0x01, 0x08,                                     // load address $0801
   0x0B, 0x08, 0x0A, 0x00, 0x9E, '2', '0', '6', '1', 0x00,
   0x00, 0x00,
   0x78,                                           // $080D SEI
   0x4C, 0x0E, 0x08,                               // $080E JMP $080E
};

// ---- On the bus --------------------------------------------------------------------------------------------------------

// The late snoop slot, every cycle while the service runs: a CPU write to the VIC, the SID or a CIA updates the shadow. The bit
// mask picks pages $D0-$D7 and $DC-$DD; colour RAM, IO1 and IO2 pass. The data was set up well before the late slot. From the
// stub's start to the restored program's first instruction the cycles are the stub's, or a held bus's that float, so they
// don't count, and thread mode may read and write the shadow then without masking.
FASTRUN void TS_LateSnoop(uint16_t Address, bool R_Wn)
{
   const uint8_t Phase = TS_F.Phase;
   if (!R_Wn && (Address & 0xF000) == 0xD000 && ((0x30FF >> ((Address >> 8) & 0x0F)) & 1) &&
       (Phase <= tspPushes || Phase == tspDone))
      TS_ShadowWrite(&TS_Shadow, Address, DataPortWaitRead());
   void (*Next)(uint16_t, bool) = fBusSnoopLateNext;
   if (Next != NULL) Next(Address, R_Wn);
}

// fBusSnoop during a freeze or restore (TS_FreezeStep): the program's own snoop answers every cycle until the interrupt's
// pushes are done, then nothing does until the restored program runs, when its snoop goes back.
FASTRUN bool TS_FreezeSnoop(uint16_t Address, bool R_Wn)
{
   const uint8_t Data = TS_NeedsData(&TS_F, R_Wn) ? DataPortWaitRead() : 0;
   const uint8_t Act = TS_FreezeStep(&TS_F, Address, R_Wn, Data);
   if (Act & tsaNMIOn) SetNMIAssert;
   if (Act & tsaNMIOff) SetNMIDeassert;
   if (Act & tsaGameOn) { SetExROMDeassert; SetGameAssert; }
   if (Act & tsaGameOff) SetGameDeassert;
   if (Act & tsaDone) fBusSnoop = TS_Held;
   if (Act & tsaTake) return true;
   if ((Act & tsaChain) && TS_Held != NULL) return TS_Held(Address, R_Wn);
   return false;
}

static inline uint8_t TS_Phase() { return *(volatile uint8_t*)&TS_F.Phase; }   // the ISR moves it on

static MASKEDRUN void TS_SetPhase(uint8_t Phase)
{
   __disable_irq();
   TS_F.Phase = Phase;
   __enable_irq();
}

// ---- The service ---------------------------------------------------------------------------------------------------------

// The masked steps, each its own MASKEDRUN function: a flash cache miss with interrupts masked would hold isrPHI2 off past a
// bus cycle (Constraints.md), and noinline keeps them out of the FLASHMEM callers.
static MASKEDRUN void TS_LateInstall()
{
   __disable_irq();
   if (fBusSnoopLate != &TS_LateSnoop)
   {  // the sample store watch, if a host has it running, moves to the slot after the shadow
      fBusSnoopLateNext = fBusSnoopLate;
      fBusSnoopLateOwner = &TS_LateSnoop;
      fBusSnoopLate = &TS_LateSnoop;
   }
   __enable_irq();
}

static MASKEDRUN void TS_LateRemove()
{
   __disable_irq();
   if (fBusSnoopLate == &TS_LateSnoop) fBusSnoopLate = fBusSnoopLateNext;
   fBusSnoopLateNext = NULL;
   fBusSnoopLateOwner = NULL;
   __enable_irq();
}

// The freeze snoop in, holding what it replaces; the stub as the ROMH image, served only on a ROMH cycle, which only Ultimax
// gives a PRG
static MASKEDRUN void TS_Arm()
{
   __disable_irq();
   TS_Held = fBusSnoop;
   HIROM_Mask = TS_StubMask;
   HIROM_Image = TS_Stub;
   TS_F.Phase = tspWaitRead;
   fBusSnoop = &TS_FreezeSnoop;
   __enable_irq();
}

// The ROMH image back, and the program's snoop if the freeze snoop still holds the slot (a restore that completed gave it back)
static MASKEDRUN void TS_Disarm()
{
   __disable_irq();
   TS_F.Phase = tspIdle;
   if (fBusSnoop == &TS_FreezeSnoop) fBusSnoop = TS_Held;
   HIROM_Image = TS_SavedHIROM;
   HIROM_Mask = TS_SavedHIROMMask;
   __enable_irq();
}

FLASHMEM void TS_Start()
{
   TS_ShadowDefaults(&TS_Shadow, (IO1[wRegVid_TOD_Clks] & rvtcNTSC) != 0);   // the launch's handler swap: no program runs yet
   TS_LateInstall();
   TS_Running = true;
   Serial.printf("Task Switching: on\n");
}

FLASHMEM void TS_Stop()
{
   TS_LateRemove();
   TS_Running = false;
}

// ---- The freeze ----------------------------------------------------------------------------------------------------------

// Arms the freeze and waits for the stub to spin. False when it never did (the program held /NMI low, or the bus stopped); the
// caller ends it with TS_EndFreeze either way.
FLASHMEM static bool TS_Freeze()
{
   TS_StubBuild(TS_Stub);
   memset(&TS_F, 0, sizeof TS_F);
   TS_Armed = true;
   TS_SavedHIROM = HIROM_Image;
   TS_SavedHIROMMask = HIROM_Mask;
   TS_Arm();

   const uint32_t Began = millis();
   while (TS_Phase() != tspReady && millis() - Began < TS_FreezemS);
   if (TS_Phase() == tspReady) return true;
   Serial.printf("Task Switching: no freeze (stopped at step %u)\n", TS_Phase());
   return false;
}

// Puts the bus back after a freeze that won't resume: the C64 goes into reset first, since the stub it spins in leaves with
// Ultimax, and the menu path that follows releases it.
FLASHMEM static void TS_EndFreeze()
{
   if (!TS_Armed) return;
   TS_Armed = false;
   if (DMA_State != DMA_S_DisableReady) CloseDMA();
   SetResetAssert;
   TS_Disarm();
   SetNMIDeassert;
   SetGameDeassert;
}

// The IO block, with the CPU held and Ultimax on: the VIC less its collision registers, the CIAs less their interrupt flags, then
// tenths of TOD again on each, since reading hours latched it.
FLASHMEM static bool TS_ReadIO(TSSnapIO *IO)
{
   uint8_t Unlatch;
   memset(IO, 0, sizeof *IO);
   bool Ok = HeldDMA(DMA_READ, 0xD000, IO->VIC, 0x1E) && HeldDMA(DMA_READ, 0xD020, IO->VIC + 0x20, 0x0F);
   for (uint8_t c = 0; c < 2 && Ok; c++)
   {
      const uint16_t B = c ? 0xDD00 : 0xDC00;
      Ok = HeldDMA(DMA_READ, B, IO->CIA[c], 0x0D) && HeldDMA(DMA_READ, B + 0xE, IO->CIA[c] + 0xE, 2) &&
           HeldDMA(DMA_READ, B + 0x8, &Unlatch, 1);
   }
   IO->Shadow = TS_Shadow;   // the late snoop leaves it alone while the stub runs (TS_LateSnoop)
   return Ok;
}

FLASHMEM static bool TS_Write(File &F, const void *Buf, size_t Len) { return F.write((const uint8_t*)Buf, Len) == Len; }

// The snapshot, with the stub spinning: hold, the RAM with all of it mapped, then Ultimax for colour RAM and IO.
FLASHMEM static bool TS_SaveTo(File &F, uint8_t *Buf)
{
   TSSnapHeader H;
   memset(&H, 0, sizeof H);
   memcpy(H.Magic, TS_Magic, sizeof H.Magic);
   H.Version = TS_Version;
   H.VidTODClks = IO1[wRegVid_TOD_Clks];
   H.Flags = tsfShadow;
   TS_HeaderFromFreeze(&H, &TS_F);
   H.IOSMask = MultiIOMask;
   H.IOSCfg = MultiIOCfg;
   H.Devices[0] = EEPROM.read(eepAdTDriveSD) & 0x1F;
   H.Devices[1] = EEPROM.read(eepAdTDriveUSB) & 0x1F;
   H.Flags |= tsfDevices;
   H.Time = (uint32_t)(Teensy3Clock.get() + (int16_t)(int8_t)IO1[rwRegTimezone] * 30 * 60);
   strlcpy(H.Name, TS_LaunchName, sizeof H.Name);
   Serial.printf("Task Switching: PC $%04x A $%02x X $%02x Y $%02x SP $%02x P $%02x $00 $%02x $01 $%02x\n",
                 H.PC, H.A, H.X, H.Y, H.SP, H.P, H.DDR, H.Port);
   if (!TS_Write(F, &H, sizeof H) || !HoldC64()) return false;

   SetGameDeassert;   // the stub left $01 at all RAM
   for (uint32_t Addr = 0; Addr < 0x10000; Addr += TS_ChunkSize)
      if (!HeldDMA(DMA_READ, (uint16_t)Addr, Buf, TS_ChunkSize) || !TS_Write(F, Buf, TS_ChunkSize)) return false;

   SetExROMDeassert;
   SetGameAssert;
   if (!HeldDMA(DMA_READ, 0xD800, Buf, 1024)) return false;
   for (uint16_t i = 0; i < 1024; i++) Buf[i] &= 0x0F;
   TSSnapIO IO;
   return TS_Write(F, Buf, 1024) && TS_ReadIO(&IO) && TS_Write(F, &IO, sizeof IO);
}

// A free "<name> NN.trs" in SD:/Snapshots, which is made if it's missing
FLASHMEM static bool TS_NewPath(char *Path, size_t Size)
{
   if (!SD.exists(TS_Dir) && !SD.mkdir(TS_Dir)) return false;
   char Stem[25];
   TS_FileStem(Stem, TS_LaunchName, sizeof Stem - 1);
   for (uint8_t n = 1; n < 100; n++)
   {
      snprintf(Path, Size, "%s/%s %02u.trs", TS_Dir, Stem, n);
      if (!SD.exists(Path)) return true;
   }
   return false;
}

// The TR button with the service running, before the menu takes over: true when the snapshot is on the card. The caller goes
// to the menu either way; on success the menu opens on the snapshots.
FLASHMEM bool TS_ButtonSnapshot()
{
   if (!TS_Running || CurrentIOHandler != IOH_MultiIO || DMA_State != DMA_S_DisableReady || !C64IsClockingPHI2()) return false;
   char Path[MaxNamePathLength];
   if (!TS_NewPath(Path, sizeof Path))
   {
      Serial.printf("Task Switching: no room on the SD card for a snapshot\n");
      return false;
   }
   uint8_t *Buf = (uint8_t*)malloc(TS_ChunkSize);
   File F = SD.open(Path, FILE_WRITE_BEGIN);
   bool Ok = Buf != NULL && F;
   if (Ok) Ok = TS_Freeze() && TS_SaveTo(F, Buf);
   TS_EndFreeze();
   if (F) F.close();
   free(Buf);
   if (!Ok)
   {
      if (F) SD.remove(Path);
      Serial.printf("Task Switching: snapshot not saved\n");
      return false;
   }
   Serial.printf("Task Switching: saved %s\n", Path);
   IO1[rWRegCurrMenuWAIT] = rmtSD;
   strcpy(DriveDirPath, TS_Dir);
   LoadDirectory(&SD);
   IO1[rwRegCursorItemOnPg] = 0;
   IO1[rwRegPageNumber] = 1;
   return true;
}

// ---- The restore -----------------------------------------------------------------------------------------------------------

FLASHMEM static bool TS_ReadHeader(File &F, TSSnapHeader *H)
{
   return F.size() == TS_FileSize && F.read((uint8_t*)H, sizeof *H) == (int)sizeof *H &&
          memcmp(H->Magic, TS_Magic, sizeof H->Magic) == 0 && H->Version == TS_Version;
}

// A .TRS picked in the menu (HandleExecution): checks the file, then turns the launch into the loader's, so the usual PRG path
// starts it. False with a message on the C64 when the file can't be restored here; *Item is unchanged then.
FLASHMEM bool TS_PrepareRestore(FS *SourceFS, const char *FullPath, StructMenuItem *Item)
{
   File F = SourceFS->open(FullPath, FILE_READ);
   TSSnapHeader H;
   const bool Valid = F && TS_ReadHeader(F, &H);
   if (F) F.close();
   if (!Valid)
   {
      SendMsgPrintfln("Not a snapshot this firmware can restore");
      return false;
   }
   if ((H.VidTODClks ^ IO1[wRegVid_TOD_Clks]) & rvtcNTSC)
   {
      SendMsgPrintfln("This snapshot is from a %s machine", (H.VidTODClks & rvtcNTSC) ? "NTSC" : "PAL");
      return false;
   }
   if (!IOS_Fits(H.IOSMask, H.IOSCfg))   // a set from another build
   {
      SendMsgPrintfln("This snapshot's Special IO set can't run with this firmware");
      return false;
   }
   if (strlen(FullPath) >= sizeof TS_RestorePath) return false;
   strcpy(TS_RestorePath, FullPath);
   TS_SetMask = H.IOSMask;
   TS_SetCfg = H.IOSCfg;
   TS_SetHasDevices = (H.Flags & tsfDevices) != 0;
   TS_SetDevices[0] = H.Devices[0];
   TS_SetDevices[1] = H.Devices[1];
   TS_SetPending = true;
   TS_RestoreFS = SourceFS;
   strlcpy(TS_LaunchName, H.Name, sizeof TS_LaunchName);
   SendMsgPrintfln("Restoring %s", H.Name[0] ? H.Name : "a snapshot");

   memcpy(RAM_Image, TS_Loader, sizeof TS_Loader);
   Item->Code_Image = RAM_Image;
   Item->Size = sizeof TS_Loader;
   Item->ItemType = rtFilePrg;
   TS_RestoreState = tsrWaitSwap;
   TS_RestoreAt = millis();
   return true;
}

struct TSPutCtx { bool Ok; };

FLASHMEM static void TS_Put(uint16_t Address, uint8_t Value, void *Ctx)
{
   TSPutCtx *C = (TSPutCtx*)Ctx;
   if (C->Ok) C->Ok = HeldDMA(DMA_WRITE, Address, &Value, 1);
}

// The KERNAL snoop's view of $01 after the restore (TDrive KERNAL, Kernal Replace): what the port drives, as no sense saw the
// stub's writes to it. An input bit reads high through the C64's pull-up.
FLASHMEM static void TS_SetHIRAM(uint8_t DDR, uint8_t Port)
{
#ifdef Fab04_KernalReplace
   const bool HIRAM = (DDR & 0x02) ? (Port & 0x02) : true;
   KDS_State = KDS_Idle;
   KDS_Read01Valid = false;
   HIRAM_State = KDS_Guess = HIRAM ? HIRAM_State_ROM : HIRAM_State_RAM;
#else
   (void)DDR; (void)Port;
#endif
}

// With the loader frozen and the stub spinning: the snapshot over everything, then the stub's patched end, which returns into it
FLASHMEM static bool TS_Restore(File &F, uint8_t *Buf)
{
   TSSnapHeader H;
   TSSnapIO IO;
   if (!TS_ReadHeader(F, &H) || !HoldC64()) return false;

   SetGameDeassert;
   for (uint32_t Addr = 0; Addr < 0x10000; Addr += TS_ChunkSize)
      if (F.read(Buf, TS_ChunkSize) != TS_ChunkSize || !HeldDMA(DMA_WRITE, (uint16_t)Addr, Buf, TS_ChunkSize)) return false;

   SetExROMDeassert;
   SetGameAssert;
   if (F.read(Buf, 1024) != 1024 || !HeldDMA(DMA_WRITE, 0xD800, Buf, 1024)) return false;
   if (F.read((uint8_t*)&IO, sizeof IO) != (int)sizeof IO) return false;
   TSPutCtx Ctx = { true };
   TS_IORestore(&IO, &TS_Put, &Ctx);
   if (!Ctx.Ok) return false;

   if (TS_Running && (H.Flags & tsfShadow)) TS_Shadow = IO.Shadow;   // the stub spins: the late snoop leaves it alone
   TS_SetHIRAM(H.DDR, H.Port);
   TS_StubPatchFinal(TS_Stub, &H);
   if (!CloseDMA()) return false;
   // The stub spins again, reading nothing the RTI watch matches; while the CPU was held the bus floated, so the watch starts
   // only now, before the stub may leave its loop
   TS_SetPhase(tspFinal);
   TS_Stub[TS_OfsGo] = 1;

   const uint32_t Began = millis();
   while (TS_Phase() != tspDone && millis() - Began < TS_FreezemS);
   if (TS_Phase() != tspDone) return false;
   Serial.printf("Task Switching: restored %s at $%04x\n", H.Name, H.PC);
   return true;
}

// loop() while a restore waits: once the menu has started the loader under the new handler, freeze it and restore. A restore
// that fails part way leaves nothing to run, so the menu comes back.
FLASHMEM void TS_Poll()
{
   switch (TS_RestoreState)
   {
      case tsrWaitSwap:
         if (fBusSnoop == &HandshakeSnoop) { TS_RestoreState = tsrSwapping; return; }
         if (millis() - TS_RestoreAt > TS_RestoreWaitmS) break;
         return;
      case tsrSwapping:
         if (fBusSnoop != &HandshakeSnoop) { TS_RestoreState = tsrSettle; TS_RestoreAt = millis(); }
         else if (millis() - TS_RestoreAt > TS_RestoreWaitmS) break;
         return;
      case tsrSettle:
         if (millis() - TS_RestoreAt < TS_SettlemS) return;
         {
            File F = TS_RestoreFS->open(TS_RestorePath, FILE_READ);
            uint8_t *Buf = (uint8_t*)malloc(TS_ChunkSize);
            bool Ok = F && Buf != NULL && DMA_State == DMA_S_DisableReady && TS_Freeze() && TS_Restore(F, Buf);
            if (F) F.close();
            free(Buf);
            TS_RestoreState = tsrIdle;
            if (Ok)
            {
               TS_Armed = false;
               TS_Disarm();   // the restored program's snoop is back already; this puts back the ROMH image
               return;
            }
            TS_EndFreeze();
            Serial.printf("Task Switching: restore failed\n");
            BtnPressed = true;   // back to the menu
            return;
         }
      default:
         TS_RestoreState = tsrIdle;
         return;
   }
   Serial.printf("Task Switching: the loader never started, no restore\n");
   TS_RestoreState = tsrIdle;
   TS_SetPending = false;
}

FLASHMEM bool TS_RestorePending() { return TS_RestoreState != tsrIdle; }

// TDriveSwift_Remap (IOH_MultiIO.c): true while a restore's launch is on its way or its program runs, with the snapshot's running
// set and cfg, which take the place of whatever Special IO is set to
FLASHMEM bool TS_RestoreSet(IOSMask *Mask, IOSCfg *Cfg)
{
   if (!TS_SetPending) return false;
   *Mask = TS_SetMask;
   *Cfg = TS_SetCfg;
   return true;
}

// TD_LoadDevices (IOH_TDrive.c): the snapshot's TDrive device numbers, SD then USB, when it has them
FLASHMEM bool TS_RestoreDevices(uint8_t *Dev)
{
   if (!TS_SetPending || !TS_SetHasDevices) return false;
   Dev[0] = TS_SetDevices[0];
   Dev[1] = TS_SetDevices[1];
   return true;
}

// MultiIOLoadSaved: back in the menu, the saved settings run again
FLASHMEM void TS_EndRestoreSet() { TS_SetPending = false; }
