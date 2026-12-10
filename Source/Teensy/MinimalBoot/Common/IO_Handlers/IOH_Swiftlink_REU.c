// SPDX-License-Identifier: MIT

// SwiftLink in IO1 and the REU in IO2, as the two cartridges sit side by side on an expander.
// Included after IOH_REU.c and IOH_Swiftlink.c, whose handlers these are.

void InitHndlr_SwiftLink_REU();
void PollingHndlr_SwiftLink_REU();

stcIOHandlers IOHndlr_SwiftLink_REU =
{
  "SwiftLink+SD-REU",           //Name of handler (IOHNameLength max)
  &InitHndlr_SwiftLink_REU,     //Called once at handler startup
  &IO1Hndlr_SwiftLink,          //IO1 R/W handler
  &IO2Hndlr_REU,                //IO2 R/W handler
  NULL,                         //ROML Read handler, in addition to any ROM data sent
  NULL,                         //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_SwiftLink_REU,  //Polled in main routine
  &CycleHndlr_SwiftLink,        //called at the end of EVERY c64 cycle
};

FLASHMEM void InitHndlr_SwiftLink_REU()
{
   // SwiftLink's queues come first, out of RAM2. The REU keeps to its 128K minimum, which RAM1's RAM_Image holds
   //  (all but 24K of it in a DbgMsgs_IO build), so RAM2 keeps the room SwiftLink has alone, which Ethernet.begin
   //  needs when ATC starts the stack after this.
   InitHndlr_SwiftLink();
   InitREU(MIN_REU_BANKS);
   fSwiftWaitPoll = &PollingHndlr_REU;
}

FLASHMEM void PollingHndlr_SwiftLink_REU()
{
   // A cache miss holds the C64 on /DMA until the REU's poll. SwiftLink's poll runs it too while it waits on the C64
   //  (fSwiftWaitPoll), but not while it waits on the network or the SD card: a miss then holds the C64 until a
   //  connect, a DHCP request or a download write returns.
   PollingHndlr_REU();
   PollingHndlr_SwiftLink();
}
