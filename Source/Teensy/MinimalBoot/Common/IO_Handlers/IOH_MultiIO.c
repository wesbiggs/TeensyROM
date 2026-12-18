// SPDX-License-Identifier: MIT
// "Multi IO" Special IO: runs the services in a set together. With None, it is all the Special IO list holds, so the settings page
// shows it as Special IO On / Off (key a). The set is two bytes in EEPROM (eepAdMultiIOMask, eepAdMultiIOMask2: MIDI, SwiftLink,
// REU, GeoRAM, USB Mouse, TDrive KERNAL, TDrive Agent, Kernal Replace, Debug, see RegMultiIOBits), its settings a third
// (eepAdMultiIOCfg: the MIDI type, SwiftLink's browser, untested sets allowed). The settings page steps each service (keys h-p,
// RegMultiIORows).
//
// At start the handler builds a table of which service answers each IO1 and IO2 register from the IO map in IOServices.h (the
// same map that decides on the settings page which sets fit), then the IO handlers below pass each access on to that service's
// own handler: one table read and one call more than the service alone. A page with one service in it (and no Debug) goes
// straight to that service's handler instead (IOS_Direct). The per-cycle callback is SwiftLink's when it is in the
// set. Init and polling run every service in the set. With Debug in the set, the IO handlers log each access as well.
//
// Init order: SwiftLink before the REU, whose banks take what RAM2 is left; the REU before Kernal Replace and TDrive KERNAL, which
// re-stage their bus snoop (InitHndlr_REU clears it) and may take the special button. Either KERNAL shares the bus snoop with the
// REU through REUSnoopShare.c.
//
// Also here: TDriveSwift_Remap, which turns a menu program's Multi IO set (IOH_MIOSet up, enumMenuMIOSets) into the set it runs,
// with the default set's TDrive, Kernal Replace and Debug.
// Included from IOHandlers.h after every service's handler (unity build, compiled as C++).

void InitHndlr_MultiIO();
void IO1Hndlr_MultiIO(uint8_t Address, bool R_Wn);
void IO2Hndlr_MultiIO(uint8_t Address, bool R_Wn);
void PollingHndlr_MultiIO();

stcIOHandlers IOHndlr_MultiIO =
{
  "Multi IO",               //Name of handler (IOHNameLength max)
  &InitHndlr_MultiIO,       //Called once at handler startup
  &IO1Hndlr_MultiIO,        //IO1 R/W handler: to the service that answers the register (the logging one with Debug)
  &IO2Hndlr_MultiIO,        //IO2 R/W handler: the same
  NULL,                     //ROML Read handler, in addition to any ROM data sent
  NULL,                     //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_MultiIO,    //Polled in main routine
  NULL,                     //called at the end of EVERY c64 cycle: set by InitHndlr_MultiIO (SwiftLink's, when in the set)
};

typedef void (*MIOAccessFn)(uint8_t Address, bool R_Wn);

static uint8_t     MIO_Own1[256], MIO_Own2[256];        // service (bit number) per IO1 / IO2 register, IOS_Free: none. Plain static (DTCM)
static MIOAccessFn MIO_IO1Fn[IOS_NumServices], MIO_IO2Fn[IOS_NumServices];
static IOSMask     MIO_Running = 0;                     // the set the handler runs

FASTRUN void IO1Hndlr_MultiIO(uint8_t Address, bool R_Wn)
{
   const uint8_t s = MIO_Own1[Address];
   if (s != IOS_Free) MIO_IO1Fn[s](Address, R_Wn);
}

FASTRUN void IO2Hndlr_MultiIO(uint8_t Address, bool R_Wn)
{
   const uint8_t s = MIO_Own2[Address];
   if (s != IOS_Free) MIO_IO2Fn[s](Address, R_Wn);
}

// Debug in the set: every IO1 / IO2 access into the trace buffer (BigBuf), as the Debug Special IO logs IO1, while the services
// answer as they would without it. A write's data is read before its service runs, which then reads it again at once (the setup
// wait is from the start of the cycle); its service runs a little later than without Debug. With DbgIOTraceLog the ISR logs every
// access itself, so these add nothing.
FASTRUN static inline void MIO_Trace(uint8_t Address, bool R_Wn, uint32_t Page, MIOAccessFn Fn)
{
#ifndef DbgIOTraceLog
   if (BigBuf == NULL) { if (Fn != NULL) Fn(Address, R_Wn); return; }
   uint32_t Entry = Address | Page;
   if (!R_Wn) Entry |= (DataPortWaitRead() << 8) | IOTLDataValid;
   if (Fn != NULL) Fn(Address, R_Wn);
   if (R_Wn) Entry |= IOTLRead;
   BigBuf[BigBufCount] = Entry;
   if (BigBufCount < BigBufSize-1) BigBufCount++;
#else
   (void)Page;
   if (Fn != NULL) Fn(Address, R_Wn);
#endif
}

FASTRUN void IO1Hndlr_MultiIOTrace(uint8_t Address, bool R_Wn)
{
   const uint8_t s = MIO_Own1[Address];
   MIO_Trace(Address, R_Wn, 0, s != IOS_Free ? MIO_IO1Fn[s] : NULL);
}

FASTRUN void IO2Hndlr_MultiIOTrace(uint8_t Address, bool R_Wn)
{
   const uint8_t s = MIO_Own2[Address];
   MIO_Trace(Address, R_Wn, IOTLIO2, s != IOS_Free ? MIO_IO2Fn[s] : NULL);
}

// The mouse alone, without the block device: its six registers, and where IOS_Map put it in IO2, the block device's ID too, as
// drivers read $DF10 to tell that the mouse is at $DF00 (docs/TR_USB_Mouse.md). Nothing else in the TR page answers.
FASTRUN static void MIO_MouseIO(uint8_t Address, bool R_Wn)
{
   if (!R_Wn) return;   // writes do nothing
   if (Address < TRBlockCmd) USBMouseIORead(Address);
   else if ((uint8_t)(Address - TRBlockId) < TRBLOCK_ID_SIZE) DataPortWriteWaitLog((uint8_t)TRBlockIdText[Address - TRBlockId]);
}

FLASHMEM static void MultiIOPrintSet(const char *Lead, IOSMask Mask, uint8_t Cfg)
{
   Serial.printf("%s $%03x:", Lead, Mask);
   for (uint8_t s = 0; s < IOS_NumServices; s++) if (Mask & (1u << s)) Serial.printf(" %s", IOSServices[s].Label);
   if (Mask & mioMIDI) Serial.printf(" (MIDI %s)", IOSSettings[IOS_RowSetting(Mask, Cfg, mrowMIDI)].Label);
   Serial.println();
}

FLASHMEM void InitHndlr_MultiIO()
{
   const IOSMask Mask = MultiIOMask;
   const uint8_t Cfg = MultiIOCfg;
   MIO_Running = 0;
   IOHndlr_MultiIO.CycleHndlr = NULL;
   IOHndlr_MultiIO.IO1Hndlr = &IO1Hndlr_MultiIO;
   IOHndlr_MultiIO.IO2Hndlr = &IO2Hndlr_MultiIO;
   for (uint8_t s = 0; s < IOS_NumServices; s++) MIO_IO1Fn[s] = MIO_IO2Fn[s] = NULL;
   if (!IOS_Fits(Mask, Cfg) || !IOS_Map(Mask, Cfg, MIO_Own1, MIO_Own2))
   {  // only a set the settings page refused gets here (edited EEPROM, another build's bits): run none of it
      for (uint16_t a = 0; a < 256; a++) MIO_Own1[a] = MIO_Own2[a] = IOS_Free;
      MultiIOPrintSet("Multi IO: this set doesn't fit, nothing runs", Mask, Cfg);
      return;
   }
   MultiIOPrintSet("Multi IO", Mask, Cfg);

   if (Mask & mioMIDI)
   {
      MIO_IO1Fn[0] = &IO1Hndlr_MIDI;
      switch (Cfg & miocMIDITypeMask)
      {
         case miocMIDIDatel:      InitHndlr_MIDI_Datel();       break;
         case miocMIDISequential: InitHndlr_MIDI_Sequential();  break;
         case miocMIDIPassport:   InitHndlr_MIDI_Passport();    break;
         default:                 InitHndlr_MIDI_NamesoftIRQ(); break;
      }
   }
   if (Mask & mioSwiftLink)
   {
      MIO_IO1Fn[1] = &IO1Hndlr_SwiftLink;
      IOHndlr_MultiIO.CycleHndlr = &CycleHndlr_SwiftLink;   // read by the ISR only once CurrentIOHandler is Multi IO
      SwiftLinkWeb = (Cfg & miocSwiftWeb) != 0;   // without the browser: a smaller queue and none of its buffers
      InitHndlr_SwiftLink();
   }
   if (Mask & mioUSBMouse)
   {
      MIO_IO1Fn[4] = MIO_IO2Fn[4] = &MIO_MouseIO;   // the page IOS_Map put it in
      if (!(Mask & mioGeoRAM)) InitUSBMouse();   // GeoRAM's init does it
   }
#ifdef Fab04_REU
   if (Mask & mioREU)
   {
      // with a KERNAL that owns the bus snoop: the hand-back (REUSnoopShare.c)
      MIO_IO2Fn[2] = (Mask & (mioTDriveKernal | mioKernalReplace)) ? &IO2Hndlr_SnoopREU : &IO2Hndlr_REU;
      REUMaxBanks = MAX_REU_BANKS;   // as much as the RAM after SwiftLink's queues allows, up to 512 KB (AllocRAMBanks)
      InitHndlr_REU();
      REUUnusedReadFF = (Mask & mioUSBMouse) != 0;   // the mouse page is in IO1: the GEOS driver must not find it at $DF10
      reuShareBase = NULL;
   }
#endif
   if (Mask & mioGeoRAM)
   {
      MIO_IO1Fn[3] = &IO1Hndlr_GeoRAM;
      MIO_IO2Fn[3] = &IO2Hndlr_GeoRAM;   // the map gives it $DF80-$DFFF only, its page registers
      InitHndlr_GeoRAM();
   }
#ifdef Fab04_KernalReplace
   if (Mask & mioKernalReplace) InitHndlr_KernalReplace();   // after the REU: re-stages KernalCheck when PreStart loaded an image
#endif
#ifdef Fab04_TDrive
   if (Mask & mioTDriveKernal)
   {
      MIO_IO1Fn[5] = &IO1Hndlr_TDrive;
      MIO_IO2Fn[5] = &IO2Hndlr_TDrive;
      InitHndlr_TDrive();   // after the REU: re-stages KernalCheck, may take the special button
   }
#endif
#ifdef TDrive_Agent
   if (Mask & mioTDriveAgent)
   {
      MIO_IO1Fn[6] = &IO1Hndlr_TDriveAgent;
      MIO_IO2Fn[6] = &IO2Hndlr_TDriveAgent;
      InitHndlr_TDriveAgent();
   }
#endif
   if (Mask & mioDebug)
   {
      IOHndlr_MultiIO.IO1Hndlr = &IO1Hndlr_MultiIOTrace;
      IOHndlr_MultiIO.IO2Hndlr = &IO2Hndlr_MultiIOTrace;
      if (!(Mask & mioMIDI)) InitHndlr_Debug();   // its USB MIDI monitor takes the callbacks MIDI needs, so only without MIDI
   }
   else
   {  // a page with one service in it goes straight to that service's handler, as its own Special IO would (IOS_Direct)
      const uint8_t d1 = IOS_Direct(MIO_Own1, IOSD_IO1);
      const uint8_t d2 = IOS_Direct(MIO_Own2, IOSD_IO2);
      if (d1 != IOS_Table) IOHndlr_MultiIO.IO1Hndlr = (d1 == IOS_Free) ? NULL : MIO_IO1Fn[d1];
      if (d2 != IOS_Table) IOHndlr_MultiIO.IO2Hndlr = (d2 == IOS_Free) ? NULL : MIO_IO2Fn[d2];
      Serial.printf("Multi IO: IO1 %s, IO2 %s\n", d1 == IOS_Table ? "by table" : "direct", d2 == IOS_Table ? "by table" : "direct");
   }
   MIO_Running = Mask;
}

FLASHMEM void PollingHndlr_MultiIO()
{
   const IOSMask Mask = MIO_Running;
   if (Mask & mioMIDI) PollingHndlr_MIDI();
   else if (Mask & mioDebug) PollingHndlr_Debug();   // the MIDI monitor
   if (Mask & mioSwiftLink) PollingHndlr_SwiftLink();
   if (Mask & mioGeoRAM) { PollUSBMouse(); PollTRBlock(); }   // all PollingHndlr_GeoRAM does
   else if (Mask & mioUSBMouse) PollUSBMouse();
#ifdef Fab04_REU
   if (Mask & mioREU) PollingHndlr_REU();
#endif
#ifdef Fab04_TDrive
   if (Mask & mioTDriveKernal) PollingHndlr_TDrive();
#endif
#ifdef TDrive_Agent
   if (Mask & mioTDriveAgent) PollingHndlr_TDriveAgent();
#endif
}

// ---- The saved set and the settings page -------------------------------------------------------------------------------------

FLASHMEM static void MultiIOShowSet()
{
   IOS_Describe(MultiIODescr, IO1[rwRegNextIOHndlr] == IOH_MultiIO, MultiIOMask, MultiIOCfg);   // rsstMultiIO
}

static uint8_t MultiIOSavedCfg() { return IOS_SavedCfg(EEPROM.read(eepAdMultiIOCfg)); }
static IOSMask MultiIOSavedMask(uint8_t Cfg)
{
   return IOS_SavedMask(EEPROM.read(eepAdMultiIOMask), EEPROM.read(eepAdMultiIOMask2), Cfg);
}

// Back in the menu (InitHndlr_TeensyROM): the running set is the saved one again.
FLASHMEM void MultiIOLoadSaved()
{
   MultiIOLaunchDrop = 0;
   MultiIOCfg  = MultiIOSavedCfg();
   MultiIOMask = MultiIOSavedMask(MultiIOCfg);
   MultiIOShowSet();
}

// setup(), once when eepAdMultiIOVer isn't MultiIOEEPVer (an update from a build with an older layout, or from one without Multi
// IO): Special IO Off and an empty set, rather than reading older values into a newer meaning. Upstream resets every setting for
// this by bumping eepSettingsVer (PR 137); this branch doesn't have that split yet, and a new eepMagicNum would stop the extension
// hosts that compare all of it. Once it does, a release with Multi IO bumps eepSettingsVer and this goes.
FLASHMEM void MultiIOResetEEPROM()
{
   if (EEPROM.read(eepAdMultiIOVer) == MultiIOEEPVer) return;
   EEPROM.write(eepAdNextIOHndlr, IOH_None);
   EEPROM.write(eepAdMultiIOMask, 0);
   EEPROM.write(eepAdMultiIOMask2, 0);
   EEPROM.write(eepAdMultiIOCfg, 0);
   EEPROM.write(eepAdMultiIOVer, MultiIOEEPVer);
   Serial.println("Multi IO settings reset: Special IO Off, no services");
}

// rsMultiIOChange (wRegMultiIOToggle): step one row of the set to its next setting that is offered (IOS_StepRow) and save it, so what
// the page shows is what runs. Nothing while Special IO is Off: the page greys the rows then, and the set waits as it was.
FLASHMEM void MultiIOChange()
{
   uint8_t Cfg  = MultiIOSavedCfg();
   IOSMask Mask = MultiIOSavedMask(Cfg);
   if (IO1[rwRegNextIOHndlr] == IOH_MultiIO)
   {
      IOS_StepRow(&Mask, &Cfg, MultiIORequest);
      EEPROM.write(eepAdMultiIOMask, (uint8_t)Mask);
      EEPROM.write(eepAdMultiIOMask2, (uint8_t)(Mask >> 8));
      EEPROM.write(eepAdMultiIOCfg, Cfg);
      MultiIOPrintSet("Multi IO set", Mask, Cfg);
   }
   MultiIOMask = Mask;
   MultiIOCfg = Cfg;
   MultiIOShowSet();
}

// ---- Menu programs and the set they run --------------------------------------------------------------------------------------
// A program the menu pairs with a Multi IO set (StructMenuItem.IOHndlrAssoc from IOH_MIOSet) runs as Multi IO, with the set its
// row of IOSMenuSets gives under the default (IOS_LaunchSet, IOServices.h). Multi IO itself runs the saved set, without
// MultiIOLaunchDrop. Any other handler runs as it asks (a cartridge, ASID, GEOS's, the C128's agent).
// Sets MultiIOMask / MultiIOCfg for the launch; the menu sets them back to the saved set (MultiIOLoadSaved). Called by
// IOHandlerSelectInit(), KERNALPreStart() and the agent's PreStart / C128 checks, so it reads only EEPROM and gives the same
// answer every time.
FLASHMEM uint8_t TDriveSwift_Remap(uint8_t ioh)
{
   const uint8_t Cfg = MultiIOSavedCfg();
   const IOSMask Saved = MultiIOSavedMask(Cfg) & ~MultiIOLaunchDrop;   // less a service is a set that still fits
   if (ioh == IOH_MultiIO) { MultiIOMask = Saved; MultiIOCfg = Cfg; return ioh; }
   if (ioh < IOH_MIOSet) return ioh;

   const IOSMask Default = (EEPROM.read(eepAdNextIOHndlr) == IOH_MultiIO) ? Saved : 0;
   IOSMask Mask;
   uint8_t ProgCfg;
   if (!IOS_LaunchSet(ioh, Default, Cfg, &Mask, &ProgCfg)) return IOH_None;   // not a set this board runs
   MultiIOMask = Mask;
   MultiIOCfg = ProgCfg;
   return IOH_MultiIO;
}
