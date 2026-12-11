// SPDX-License-Identifier: MIT
// "SwiftLink+REU" Special IO for TeensyROM+: the SwiftLink / Turbo232 modem emulation (IOH_Swiftlink.c) and the REU (IOH_REU.c)
// at the same time, as the two cartridges sit side by side on an expander. Chosen with the Special IO service switches
// (IOServices.h); the a/A list doesn't show it.
//   IO1 $DE00-$DE03, $DE07 -> SwiftLink ACIA and Turbo232 speed register
//   IO2 $DF00-$DFFF        -> REU registers (11 registers, repeated every 32 bytes as on a real 1764/1750)
//   per-cycle callback -> SwiftLink (NMI timing); init and polling run both.
// Memory: as in "TDrive+Swift+REU" (IOH_TDriveSwiftREU.c), SwiftLink's receive queues come first, out of RAM2, and the REU
// gets the 128 KB RAM1 image plus whatever RAM2 is left, rounded down to a power of two by InitHndlr_REU.
// Included from IOHandlers.h after IOH_REU.c and IOH_Swiftlink.c (unity build, compiled as C++).

void InitHndlr_Swiftlink_REU();
void PollingHndlr_Swiftlink_REU();

stcIOHandlers IOHndlr_Swiftlink_REU =
{
  "SwiftLink+REU",            //Name of handler (IOHNameLength max)
  &InitHndlr_Swiftlink_REU,   //Called once at handler startup
  &IO1Hndlr_SwiftLink,        //IO1 R/W handler: the ACIA
  &IO2Hndlr_REU,              //IO2 R/W handler: the REU registers
  NULL,                       //ROML Read handler, in addition to any ROM data sent
  NULL,                       //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_Swiftlink_REU,//Polled in main routine
  &CycleHndlr_SwiftLink,      //called at the end of EVERY c64 cycle
};

FLASHMEM void InitHndlr_Swiftlink_REU()
{
   // SwiftLink first: its fixed-size queues must fit, and the REU takes what RAM2 is left (as in IOH_TDriveSwiftREU.c).
   InitHndlr_SwiftLink();
   InitHndlr_REU();
}

FLASHMEM void PollingHndlr_Swiftlink_REU()
{
   PollingHndlr_SwiftLink();
   PollingHndlr_REU();
}
