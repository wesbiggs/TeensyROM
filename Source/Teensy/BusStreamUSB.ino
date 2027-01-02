// SPDX-License-Identifier: MIT

// The thread mode half of BusStream.h: starting and stopping the stream, and handing it to USB.

#ifdef BusStreamBuild

static uint8_t *BusStreamAlloc;
static uint32_t BusStreamStalleduS, BusStreamLookeduS, BusStreamLoopMaxuS;
static bool BusStreamInCommand;

// One C64 cycle in 1/256 ARM cycles, from the stamps isrPHI2 takes; 0 when Phi2 is not running.
FLASHMEM static uint32_t BusStreamTimePeriod()
{
   const uint32_t Nominal = nSToCyc(nS_MaxAdj == Def_nS_MaxAdjNTSC ? 978 : 1015);
   uint32_t Began = LastCycCnt;
   const uint32_t Start = ARM_DWT_CYCCNT;
   delayMicroseconds(2100);
   const uint32_t Took = LastCycCnt - Began;
   if (Took < Nominal * 1000 || ARM_DWT_CYCCNT - LastCycCnt > Nominal * 50 || Took > ARM_DWT_CYCCNT - Start + Nominal * 2) return 0;
   const uint32_t Cycles = (Took + Nominal / 2) / Nominal;
   return ((uint64_t)Took << 8) / Cycles;
}

FLASHMEM static void BusStreamStop()
{
   BusStream.On = false;
   __asm__ volatile("" ::: "memory");
   free(BusStreamAlloc);
   BusStreamAlloc = NULL;
   BusStream.Ring = NULL;
}

// Called from loop() while the stream is on. FASTRUN: flash reads here compete with the ring for the cache.
FASTRUN void BusStreamService()
{
   const uint32_t Now = micros();
   const uint32_t Since = Now - BusStreamLookeduS;
   if (Since > BusStreamLoopMaxuS) BusStreamLoopMaxuS = Since;
   BusStreamLookeduS = Now;

   const uint32_t Ready = BusStream.Head - BusStream.Tail;
   if (Ready < BusStreamBatch) return;
   // All but the buffer that is next in line are free, so that one is too: it was queued before them
   if (Serial.availableForWrite() < (int)((BusStreamBatch - 1) * sizeof(BusStreamPacket)))
   {
      // Not the time a long command took: its reply can have filled USB just now, with the host reading all along
      // A host in the middle of a command may not read until it has sent all of it.
      if (Since < BusStreamAwayuS && !BusStreamInCommand) BusStreamStalleduS += Since;
      if (BusStreamStalleduS > BusStreamStalluS) BusStreamStop();
      return;
   }
   for (uint32_t Num = 0; Num < BusStreamBatch; Num++)
   {
      BusStreamPacket &P = BusStream.Ring[BusStream.Tail % BusStream.Slots];
      P.Magic = BusStreamMagic;
      P.LoopMaxuS = BusStreamLoopMaxuS;
      P.Backlog = Ready - Num;
      P.Slots = BusStream.Slots;
      P.CycPerSec = F_CPU_ACTUAL;
      P.Period = (BusStream.Period << 8) + BusStream.PeriodFrac;
      if (Serial.write((const uint8_t *)&P, sizeof P) != sizeof P) { BusStreamStop(); return; }
      __asm__ volatile("" ::: "memory");
      BusStream.Tail = BusStream.Tail + 1;
      BusStreamLoopMaxuS = 0;
   }
   BusStreamStalleduS = 0;
}

// For a command that takes long, where the host can take packets: after all of one answer and before the next.
FASTRUN void BusStreamKeepUp()
{
   if (!BusStream.On) return;
   BusStreamInCommand = true;
   BusStreamService();
   BusStreamInCommand = false;
}

// Instead of delay() where the C64 is running or about to: the ring lasts 32 ms, and what is lost
// while a program starts are the writes that set up its screen.
FLASHMEM void BusStreamDelay(uint32_t mS)
{
   const uint32_t Start = millis();
   while (millis() - Start < mS)
   {
      if (BusStream.On) BusStreamService();
      yield();
   }
}

// Receive <-- BusStreamToken (0x64F5)
// Receive <-- Mode: 0 = stop, 1 = start; nS from Phi2 rising to reading the data of a C64 read (Hi,Low), 0 = default
// Send --> start: AckToken 0x64CC and then packets (BusStream.h), or 0x9b7f and the reason
//          stop: "BSSE", cycles counted (4), cycles that found the ring full (4), packets sent (4); Low first
FLASHMEM void BusStreamCommand()
{
   uint32_t Mode, ReadnS;
   if (!GetUInt(&Mode, 1) || !GetUInt(&ReadnS, 2)) { SendU16(FailToken); return; }
   if (CmdChannel != &Serial)
   {
      SendU16(FailToken);
      CmdChannel->println(PSTR("Bus stream is USB serial only"));
      return;
   }
   if (ReadnS > Max_nS_BusStreamRead)
   {
      SendU16(FailToken);
      CmdChannel->println(PSTR("Read time must be 0 to 500 nS"));
      return;
   }
   if (Mode == 0)
   {
      if (BusStream.On) BusStreamStop();
      SendU32(BusStreamEndMagic);
      SendU32(BusStream.Cycle);
      SendU32(BusStream.Dropped);
      SendU32(BusStream.Tail);
      FlushCmdChannel(CmdChannel);
      return;
   }
   if (BusStream.On) BusStreamStop();
   const uint32_t Period = BusStreamTimePeriod();
   if (Period == 0)
   {
      SendU16(FailToken);
      CmdChannel->println(PSTR("The C64 bus is not clocking"));
      return;
   }
   uint32_t Slots = BusStreamMaxSlots;
   while ((BusStreamAlloc = (uint8_t *)malloc(Slots * sizeof(BusStreamPacket) + 32)) == NULL && Slots > 2 * BusStreamBatch) Slots /= 2;
   if (BusStreamAlloc == NULL)
   {
      SendU16(FailToken);
      CmdChannel->println(PSTR("Not enough free memory"));
      return;
   }
   BusStreamReadnS = ReadnS ? ReadnS : Def_nS_BusStreamRead;
   SendU16(AckToken);
   FlushCmdChannel(CmdChannel);

   BusStream.Ring = (BusStreamPacket *)(((uintptr_t)BusStreamAlloc + 31) & ~(uintptr_t)31);
   BusStream.Slots = Slots;
   BusStream.Period = Period >> 8;
   BusStream.PeriodFrac = Period & 0xFF;
   BusStream.Frac = BusStream.Head = BusStream.Tail = BusStream.Cycle = BusStream.Dropped = 0;
   BusStream.Skip = 0;
   BusStream.Put = NULL;
   BusStreamStalleduS = 0;
   BusStreamLookeduS = micros();
   BusStreamLoopMaxuS = 0;
   BusStreamArm();
}

// The first Phi2 rise after this is cycle 0
MASKEDRUN static void BusStreamArm()
{
   __disable_irq();
   BusStream.Next = LastCycCnt + BusStream.Period;
   BusStream.On = true;
   __enable_irq();
}

#endif
