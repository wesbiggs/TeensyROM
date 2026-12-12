// SPDX-License-Identifier: MIT
// "Multi IO" Special IO: runs the services in a set together, from one entry in the Special IO list. The set is a byte in EEPROM
// (eepAdMultiIOMask: MIDI, SwiftLink, REU, GeoRAM, USB Mouse, TDrive KERNAL, TDrive Agent, see RegMultiIOBits), its settings
// another (eepAdMultiIOCfg: the MIDI type). The settings page switches the services (keys h-n, o for the MIDI type).
//
// At start the handler builds a table of which service answers each IO1 and IO2 register from the IO map in IOServices.h (the
// same map that decides on the settings page which sets fit), then the IO handlers below pass each access on to that service's
// own handler: one table read and one call more than the service alone. The per-cycle callback is SwiftLink's when it is in the
// set. Init and polling run every service in the set.
//
// Init order: SwiftLink before the REU, whose banks take what RAM2 is left; the REU before TDrive
// KERNAL, which re-stages its bus snoop and may take the special button. TDrive KERNAL and the REU share the bus snoop through
// IOH_TDriveREU.c (TDREU_Snoop).
//
// Also here: TDriveSwift_Remap, which gives a program the menu pairs with SwiftLink, MIDI, the REU... the default set's TDrive.
// Included from IOHandlers.h after every service's handler (unity build, compiled as C++).

void InitHndlr_MultiIO();
void IO1Hndlr_MultiIO(uint8_t Address, bool R_Wn);
void IO2Hndlr_MultiIO(uint8_t Address, bool R_Wn);
void PollingHndlr_MultiIO();

stcIOHandlers IOHndlr_MultiIO =
{
  "Multi IO",               //Name of handler (IOHNameLength max)
  &InitHndlr_MultiIO,       //Called once at handler startup
  &IO1Hndlr_MultiIO,        //IO1 R/W handler: to the service that answers the register
  &IO2Hndlr_MultiIO,        //IO2 R/W handler: the same
  NULL,                     //ROML Read handler, in addition to any ROM data sent
  NULL,                     //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_MultiIO,    //Polled in main routine
  NULL,                     //called at the end of EVERY c64 cycle: set by InitHndlr_MultiIO (SwiftLink's, when in the set)
};

typedef void (*MIOAccessFn)(uint8_t Address, bool R_Wn);

static uint8_t     MIO_Own1[256], MIO_Own2[256];        // service (bit number) per IO1 / IO2 register, IOS_Free: none. Plain static (DTCM)
static MIOAccessFn MIO_IO1Fn[IOS_NumServices], MIO_IO2Fn[IOS_NumServices];
static uint8_t     MIO_Running = 0;                     // the set the handler runs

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

// The mouse alone, without the block device: its six registers, and where IOS_Map put it in IO2, the block device's ID too, as
// drivers read $DF10 to tell that the mouse is at $DF00 (docs/TR_USB_Mouse.md). Nothing else in the TR page answers.
FASTRUN static void MIO_MouseIO(uint8_t Address, bool R_Wn)
{
   if (!R_Wn) return;   // writes do nothing
   if (Address < TRBlockCmd) USBMouseIORead(Address);
   else if ((uint8_t)(Address - TRBlockId) < TRBLOCK_ID_SIZE) DataPortWriteWaitLog((uint8_t)TRBlockIdText[Address - TRBlockId]);
}

FLASHMEM static void MultiIOPrintSet(const char *Lead, uint8_t Mask, uint8_t Cfg)
{
   Serial.printf("%s $%02x:", Lead, Mask);
   for (uint8_t s = 0; s < IOS_NumServices; s++) if (Mask & (1u << s)) Serial.printf(" %s", IOSServices[s].Label);
   if (Mask & mioMIDI) Serial.printf(" (%s)", IOSMIDITypes[Cfg & miocMIDITypeMask]);
   Serial.println();
}

FLASHMEM void InitHndlr_MultiIO()
{
   const uint8_t Mask = MultiIOMask, Cfg = MultiIOCfg;
   MIO_Running = 0;
   IOHndlr_MultiIO.CycleHndlr = NULL;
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
   #ifdef Fab04_TDrive
      MIO_IO2Fn[2] = (Mask & mioTDriveKernal) ? &IO2Hndlr_TDriveREU : &IO2Hndlr_REU;   // with TDrive KERNAL: the snoop hand-back
   #else
      MIO_IO2Fn[2] = &IO2Hndlr_REU;
   #endif
      InitHndlr_REU();
      REUUnusedReadFF = (Mask & mioUSBMouse) != 0;   // the mouse page is in IO1: the GEOS driver must not find it at $DF10
   #ifdef Fab04_TDrive
      tdReuBase = NULL;
   #endif
   }
#endif
   if (Mask & mioGeoRAM)
   {
      MIO_IO1Fn[3] = &IO1Hndlr_GeoRAM;
      MIO_IO2Fn[3] = &IO2Hndlr_GeoRAM;   // the map gives it $DF80-$DFFF only, its page registers
      InitHndlr_GeoRAM();
   }
#ifdef Fab04_TDrive
   if (Mask & mioTDriveKernal)
   {
      MIO_IO1Fn[5] = &IO1Hndlr_TDrive;
      MIO_IO2Fn[5] = &IO2Hndlr_TDrive;
      InitHndlr_TDrive();   // last: re-stages KernalCheck, may take the special button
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
   MIO_Running = Mask;
}

FLASHMEM void PollingHndlr_MultiIO()
{
   const uint8_t Mask = MIO_Running;
   if (Mask & mioMIDI) PollingHndlr_MIDI();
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
   IOS_Describe(MultiIODescr, MultiIOMask, MultiIOCfg);   // rsstMultiIO
}

// Back in the menu (InitHndlr_TeensyROM): the running set is the saved one again.
static uint8_t MultiIOSavedCfg() { return IOS_SavedCfg(EEPROM.read(eepAdMultiIOCfg)); }
static uint8_t MultiIOSavedMask(uint8_t Cfg) { return IOS_SavedMask(EEPROM.read(eepAdMultiIOMask), Cfg); }

FLASHMEM void MultiIOLoadSaved()
{
   MultiIOCfg  = MultiIOSavedCfg();
   MultiIOMask = MultiIOSavedMask(MultiIOCfg);
   MultiIOShowSet();
}

// setup(), once after an update (eepAdMultiIOVer): move a Special IO saved by an older build over (IOS_MigrateIOH), and give the
// Multi IO bytes values this build wrote, so a byte left at 0xff never reads as a set.
FLASHMEM void MultiIOMigrateEEPROM()
{
   if (EEPROM.read(eepAdMultiIOVer) == MultiIOEEPVer) return;
   const uint8_t Cfg = MultiIOSavedCfg();
   const uint8_t Saved = EEPROM.read(eepAdNextIOHndlr);
   uint8_t Mask;
   const uint8_t Ioh = IOS_MigrateIOH(Saved, MultiIOSavedMask(Cfg), &Mask);
   if (Ioh != Saved) EEPROM.write(eepAdNextIOHndlr, Ioh);
   EEPROM.write(eepAdMultiIOMask, Mask);
   EEPROM.write(eepAdMultiIOCfg, Cfg);
   EEPROM.write(eepAdMultiIOVer, MultiIOEEPVer);
   Serial.printf("Multi IO settings: Special IO %u -> %u, set %02x\n", Saved, Ioh, Mask);
}

// rsMultiIOChange (wRegMultiIOToggle, wRegMultiIOMIDINext): switch one service, or the MIDI type, when the set still fits; save
// the set and select Multi IO, so what the page shows is what runs.
FLASHMEM void MultiIOChange()
{
   uint8_t Cfg  = MultiIOSavedCfg();
   uint8_t Mask = MultiIOSavedMask(Cfg);
   if (MultiIORequest == MultiIOReqMIDINext) Cfg = IOS_NextMIDIType(Mask, Cfg);
   else Mask = IOS_Toggle(Mask, Cfg, (uint8_t)MultiIORequest);
   EEPROM.write(eepAdMultiIOMask, Mask);
   EEPROM.write(eepAdMultiIOCfg, Cfg);
   if (IO1[rwRegNextIOHndlr] != IOH_MultiIO)
   {
      IO1[rwRegNextIOHndlr] = IOH_MultiIO;
      EEPROM.write(eepAdNextIOHndlr, IOH_MultiIO);
   }
   MultiIOMask = Mask;
   MultiIOCfg = Cfg;
   MultiIOShowSet();
   MultiIOPrintSet("Multi IO set", Mask, Cfg);
}

// ---- Programs the menu pairs with a Special IO ---------------------------------------------------------------------------------
// When the default Special IO holds TDrive (a Multi IO set with either TDrive, or a TDrive handler saved by an older build), a
// program the menu pairs with SwiftLink, MIDI, the REU, GeoRAM or the mouse runs as Multi IO with its own services plus the
// default's TDrive (and for a SwiftLink program the default's REU), if that set fits (IOS_LaunchMask); otherwise as it asks. A
// program paired with TDrive alone (TDrive Config) runs with the default. Sets MultiIOMask / MultiIOCfg for the launch; the
// menu sets them back to the saved set (MultiIOLoadSaved). Called by IOHandlerSelectInit(), KERNALPreStart() and the agent's
// PreStart / C128 checks, so it reads only EEPROM and gives the same answer every time.
FLASHMEM uint8_t TDriveSwift_Remap(uint8_t ioh)
{
   const uint8_t Pref = EEPROM.read(eepAdNextIOHndlr);
   uint8_t Cfg = MultiIOSavedCfg();
   const uint8_t Default = (Pref == IOH_MultiIO) ? MultiIOSavedMask(Cfg) : IOS_MaskOf(Pref, &Cfg);
   if (Pref == IOH_MultiIO) { MultiIOMask = Default; MultiIOCfg = Cfg; }
   if (!(Default & IOS_TDriveBits) || ioh == Pref || ioh == IOH_MultiIO) return ioh;

   uint8_t ProgCfg = Cfg;
   const uint8_t ProgMask = IOS_MaskOf(ioh, &ProgCfg);
   if (ProgMask == 0) return ioh;                              // not a service program (a cartridge, ASID...): as it asks
   if (!(ProgMask & ~IOS_TDriveBits)) return Pref;             // a TDrive program (TDrive Config) runs with the default
   const uint8_t Mask = IOS_LaunchMask(Default, ProgMask);
   if (!IOS_Fits(Mask, ProgCfg)) return ioh;
   MultiIOMask = Mask;
   MultiIOCfg = ProgCfg;
   return IOH_MultiIO;
}
