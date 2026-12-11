// "TDrive+SwiftLink" Special IO for TeensyROM+: the virtual-drive KERNAL (IOH_TDrive.c) together with the SwiftLink / Turbo232
// modem emulation (IOH_Swiftlink.c), so a terminal such as CCGMS can download to device 8/9 through the normal KERNAL.
//   IO1 $DE00-$DE0F -> SwiftLink ACIA ($DE00-$DE03, Turbo232 speed register $DE07)
//   IO1 $DE10-$DE1A -> TDrive mailbox, IO2 $DF80-$DFFF -> TDrive 128-byte window
//   per-cycle callback -> SwiftLink (NMI timing); init and polling run both.
// Included from IOHandlers.h after IOH_TDrive.c and IOH_Swiftlink.c (unity build, compiled as C++).

void InitHndlr_TDriveSwift();
void IO1Hndlr_TDriveSwift(uint8_t Address, bool R_Wn);
void PollingHndlr_TDriveSwift();

stcIOHandlers IOHndlr_TDriveSwift =
{
  "TDrive+SwiftLink",       //Name of handler (IOHNameLength max)
  &InitHndlr_TDriveSwift,   //Called once at handler startup
  &IO1Hndlr_TDriveSwift,    //IO1 R/W handler: ACIA below $10, mailbox registers above
  &IO2Hndlr_TDrive,         //IO2 R/W handler: 128-byte data window at $DF80
  NULL,                     //ROML Read handler, in addition to any ROM data sent
  NULL,                     //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_TDriveSwift,//Polled in main routine
  &CycleHndlr_SwiftLink,    //called at the end of EVERY c64 cycle
};

// Kept for settings saved by older builds; Multi IO (IOH_MultiIO.c) runs TDrive KERNAL and SwiftLink together now.

FLASHMEM void InitHndlr_TDriveSwift()
{
   InitHndlr_SwiftLink();     // allocates the receive queues and frees the drive menu, as for plain SwiftLink
   InitHndlr_TDrive();        // re-stages the KERNAL bus hook
}

FASTRUN void IO1Hndlr_TDriveSwift(uint8_t Address, bool R_Wn)
{
   if (Address < TD_MboxBase) IO1Hndlr_SwiftLink(Address, R_Wn);
   else IO1Hndlr_TDrive(Address, R_Wn);
}

FLASHMEM void PollingHndlr_TDriveSwift()
{
   PollingHndlr_SwiftLink();
   PollingHndlr_TDrive();
}
