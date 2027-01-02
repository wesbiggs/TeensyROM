// SPDX-License-Identifier: MIT

// Streams every C64 bus cycle isrPHI2 sees to the USB serial host, and says where any are missing.
// DbgBusStream builds only (TeensyROM.h), TR+ only; the command that starts it is in BusStreamUSB.ino.
//
// isrPHI2 fills 2 KiB packets in a ring in RAM2; loop() sends them. A packet is a 32 byte header and
// 504 entries of 4 bytes: flags, data, address low, address high. An entry with BusStreamGap set is not
// a cycle: its other three bytes (low first) count cycles that were not recorded there.
// All of the ISR's own state is in RAM1. The ring can't be, there is no room.

enum : uint8_t
{
   BusStreamRead   = 0x01,  // R/W high
   BusStreamBA     = 0x02,  // BA high: the CPU, not the VIC, has the bus
   BusStreamLate   = 0x04,  // Phi2 was low again when the data had been read: address and data are not to be trusted
   BusStreamDriven = 0x08,  // the TR answered this read, and the data is what it put out
   BusStreamIO     = 0x10,  // IO1 or IO2 selected
   BusStreamROM    = 0x20,  // ROML or ROMH selected
   BusStreamDMA    = 0x40,  // the TR holds /DMA, or is about to
   BusStreamGap    = 0x80,  // not a cycle, with the reason below
   // with BusStreamGap:
   BusStreamGapDMA   = 0x01,  // the TR's DMA transfer ran in at least one of them
   BusStreamGapSnoop = 0x02,  // a bus snoop handler or the global Kernal replacement took at least one of them
                              // neither: isrPHI2 was not run in time
};

enum : uint32_t
{
   BusStreamMagic     = 0x31535342,  // "BSS1"
   BusStreamEndMagic  = 0x45535342,  // "BSSE"
   BusStreamEntries   = 504,
   BusStreamBatch     = 4,           // packets handed to USB at once: each batch costs one slow endpoint prime
   BusStreamMaxSlots  = 64,
   BusStreamStalluS   = 3000000,     // the host has stopped reading for this long: stop
   BusStreamAwayuS    = 1000000,     // loop() was away for this long: says nothing about the host
};

struct BusStreamPacket
{
   uint32_t Magic;
   uint32_t Seq;         // counts packets
   uint32_t Cycle;       // number of the first cycle in Entry[], counting the missing ones too
   uint32_t Dropped;     // cycles so far that found the ring full
   uint32_t LoopMaxuS;   // longest time between two looks at the ring from loop(), since the packet before
   uint16_t Backlog;     // packets waiting when this one was sent
   uint16_t Slots;       // size of the ring
   uint32_t CycPerSec;   // F_CPU_ACTUAL
   uint32_t Period;      // C64 cycle, in 1/256 ARM cycles
   uint32_t Entry[BusStreamEntries];
};
static_assert(sizeof(BusStreamPacket) == 2048, "BusStreamPacket is sent as is, and fills one USB serial buffer");

static struct
{
   volatile bool On;
   uint8_t Skip;                 // BusStreamGap reasons since the last recorded cycle
   uint32_t Entered;             // LastCycCnt as this isrPHI2 took it: an REU transfer the IO2 handler runs moves LastCycCnt on
   uint32_t *Put, *End;          // next entry, end of the packet; Put NULL: ring full
   uint32_t Next;                // when the next Phi2 rise is due, ARM cycles
   uint32_t Period, PeriodFrac, Frac;
   uint32_t Cycle;               // number of the next cycle
   uint32_t Dropped;
   uint32_t Slots;
   BusStreamPacket *Ring;
   volatile uint32_t Head, Tail; // packets finished by the ISR, packets sent
} BusStream;

volatile uint32_t BusStreamDrove;  // GPIO7 bits the TR put on the data bus in this cycle, | BusStreamDroveAny
#define BusStreamDroveAny  0x80000000
// From Phi2 rising to reading the data bus in a cycle where the C64 reads. NTSC C64 + TR+: every value
// from 280 to 370 read RAM right, 380 was sometimes too late.
const uint32_t Def_nS_BusStreamRead = 340;
// Phi2 is low from about 490. Past about 900 every isrPHI2 runs into the next one, and loop() never runs again.
const uint32_t Max_nS_BusStreamRead = 500;
uint32_t BusStreamReadnS = Def_nS_BusStreamRead;

// Starting a USB transfer (ENDPTPRIME) blocks the GPIO bus for about 700 nS, so usb1_prime_in_phi2_window() waits for
// a moment early enough for that to be over when the next cycle is decoded: before nS_USBPrimeDeadline. A read that is
// recorded takes longer than that, and then the next cycle is answered late: a program that loads gets a wrong byte.
// So while it waits, reads are taken at the early end of what works, and the interrupt is done in time.
volatile bool BusStreamHurry;
const uint32_t nS_BusStreamHurry = 300;
const uint32_t nS_BusStreamCountFirst = 260;   // the latest start of BusStreamMissed() that is over by nS_BusStreamHurry

__attribute__((always_inline)) inline void BusStreamOpen()
{
   if (BusStream.Head - BusStream.Tail >= BusStream.Slots) { BusStream.Put = NULL; return; }
   BusStreamPacket &P = BusStream.Ring[BusStream.Head % BusStream.Slots];
   P.Seq = BusStream.Head;
   P.Cycle = BusStream.Cycle;
   P.Dropped = BusStream.Dropped;
   BusStream.Put = P.Entry;
   BusStream.End = P.Entry + BusStreamEntries;
}

__attribute__((always_inline)) inline void BusStreamPut(uint32_t Entry)
{
   *BusStream.Put++ = Entry;
   if (BusStream.Put == BusStream.End)
   {
      __asm__ volatile("" ::: "memory");
      BusStream.Head = BusStream.Head + 1;
      BusStream.Put = NULL;   // opened by the next entry, which knows its cycle number
   }
}

// Cycles isrPHI2 was not run for between the last one recorded and this one, or -1 when this interrupt
// belongs to a cycle that is already accounted for.
__attribute__((always_inline)) inline int32_t BusStreamMissed(uint32_t Entered)
{
   int32_t Off = Entered - BusStream.Next, Missed = 0;
   if (Off < -(int32_t)(BusStream.Period / 2)) return -1;
   // An entry is late, never early, so an early one corrects the due time at once and a late one hardly
   if (Off + (int32_t)(BusStream.Period / 32) >= (int32_t)BusStream.Period)
   {
      Missed = ((uint64_t)(uint32_t)(Off + BusStream.Period / 32) << 8) / ((BusStream.Period << 8) + BusStream.PeriodFrac);
      const uint32_t Whole = Missed * BusStream.PeriodFrac + BusStream.Frac;
      BusStream.Next += Missed * BusStream.Period + (Whole >> 8);
      BusStream.Frac = Whole & 0xFF;
      Off = Entered - BusStream.Next;
   }
   BusStream.Next += Off < 0 ? Off : Off >> 6;
   BusStream.Frac += BusStream.PeriodFrac;
   BusStream.Next += BusStream.Period + (BusStream.Frac >> 8);
   BusStream.Frac &= 0xFF;
   return Missed;
}

// Missed: from BusStreamMissed, not negative. Opening a packet fills its header in RAM2, which can hold up the GPIO
// reads after it for more than 150 nS, so this comes after the data has been read.
__attribute__((always_inline)) inline void BusStreamSkipTo(int32_t Missed)
{
   if (BusStream.Put == NULL) BusStreamOpen();
   if (Missed == 0) return;
   if (BusStream.Put == NULL) BusStream.Dropped += Missed;
   else BusStreamPut(((uint32_t)Missed << 8) | BusStreamGap | BusStream.Skip);
   BusStream.Cycle += Missed;
   if (BusStream.Put == NULL) BusStreamOpen();
}

// Transferred: a DMA transfer ran after this cycle, before the interrupt returned
__attribute__((always_inline)) inline void BusStreamRecord(uint16_t Address, uint8_t Data, uint8_t Flags, bool Transferred)
{
   BusStream.Skip = Transferred ? BusStreamGapDMA : 0;
   if (BusStream.Put == NULL) BusStream.Dropped++;
   else BusStreamPut(((uint32_t)Address << 16) | ((uint32_t)Data << 8) | Flags);
   BusStream.Cycle++;
}

#ifndef BusStreamHostTest

// Last in the Phi2 high half of isrPHI2. GPIO_6 and GPIO_9 are the words this cycle was decoded from.
__attribute__((always_inline)) inline void BusStreamTap(uint32_t GPIO_6, uint32_t GPIO_9)
{
   if (!BusStream.On) return;
   uint8_t Flags = 0;
   if (GP6_R_Wn(GPIO_6)) Flags |= BusStreamRead;
   if (GP9_BA(GPIO_9)) Flags |= BusStreamBA;
   if (!GP9_IO1n(GPIO_9) || !GP9_IO2n(GPIO_9)) Flags |= BusStreamIO;
   if (!GP9_ROML(GPIO_9) || !GP9_ROMH(GPIO_9)) Flags |= BusStreamROM;
   if (DMA_State != DMA_S_DisableReady && DMA_State != DMA_S_Parked) Flags |= BusStreamDMA;
   uint32_t Bus = BusStreamDrove;
   if (Bus & BusStreamDroveAny) Flags |= BusStreamDriven;
   // Counting before the read saves time at the end of the cycle, for USB. An interrupt that began late reads first
   const bool CountFirst = (Flags & (BusStreamRead | BusStreamDriven)) == BusStreamRead
                        && ARM_DWT_CYCCNT - StartCycCnt < nSToCyc(nS_BusStreamCountFirst);
   int32_t Missed = CountFirst ? BusStreamMissed(BusStream.Entered) : 0;
   if (!(Flags & BusStreamDriven))
   {
      __asm__ volatile("" ::: "memory");   // all of the above first
      // the C64's memory answers a read much later than its CPU puts out a write
      if (!(Flags & BusStreamRead)) WaitUntil_nS(nS_DataSetup);
      else WaitUntil_nS(BusStreamHurry && BusStreamReadnS > nS_BusStreamHurry ? nS_BusStreamHurry : BusStreamReadnS);
      Bus = ReadGPIO7;
      if (!GP6_Phi2(ReadGPIO6)) Flags |= BusStreamLate;
   }
   if (!CountFirst) Missed = BusStreamMissed(BusStream.Entered);
   if (Missed < 0) return;
   BusStreamSkipTo(Missed);
   BusStreamRecord(GP6_Address(GPIO_6), GP7_DataByte(Bus), Flags, LastCycCnt != BusStream.Entered);
}

#endif
