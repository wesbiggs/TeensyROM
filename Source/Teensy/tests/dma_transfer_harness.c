// DMATransferISR() and DMADrivenTransfer() as DMAControl.c has them (DMA_CODE), over a clock that turns Phi2 at every second look at it.
// Prints each byte the DMA writes, and "skip" for each call that a cycle of the VIC's ends.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t Looks, StartCycCnt, DMA_Length, DMA_Count, DMA_StartAddr;
static uint8_t *DMA_Buffer, DMA_State;
static bool DMA_RnW, DMA_FixC64Addr, DMA_AutoRun, DMA_ThenNMI;
static const uint8_t *DMA_Expect;
static uint8_t DMA_StepsLeft, DMA_DrivenEnd;
static uint32_t LastCycCnt, GPIO6_ISR;
static struct { bool RnW; uint32_t Addr, Len; uint8_t *Buf; } *DMA_NextStep;
static int TakeAt, Cycles;
enum { DMA_S_TransferComplete = 1, DMA_S_DisableReady, DMA_S_TransferReady, DMA_S_Parked };

#define FASTRUN static
#define CORE_PIN1_BITMASK 0
#define NVIC_CLEAR_PENDING(irq)
#define SetNMIAssert
#define SetDMADeassert
#define ARM_DWT_CYCCNT 0
#define ReadGPIO6 (++Looks >> 1 & 1)
#define GP6_Phi2(r) (r)
#define ReadGPIO9 0
#define GP9_BA(r) 1

static bool DMAByte(uint8_t *Data)
{
   if (++Cycles == TakeAt) { printf("skip\n"); return false; }
   printf("%04x %02x\n", DMA_StartAddr + (DMA_FixC64Addr ? 0 : DMA_Count), *Data);
   return true;
}

#include DMA_CODE

int main(int argc, char **argv)
{  // isr or driven, r or w, whether the address is fixed, address, bytes, the cycle the VIC takes (0 for none)
   uint8_t Data[16];
   for (int i = 0; i < 16; i++) Data[i] = 0x80 + i;
   DMA_Buffer = Data;
   DMA_RnW = argv[2][0] == 'r';
   DMA_FixC64Addr = argv[3][0] == '1';
   DMA_StartAddr = strtoul(argv[4], NULL, 16);
   DMA_Length = atoi(argv[5]);
   TakeAt = atoi(argv[6]);
   if (argv[1][0] == 'd')
   {
      DMA_DrivenEnd = DMA_S_Parked;
      DMADrivenTransfer();
      return DMA_State != DMA_S_Parked;
   }
   while (DMA_State != DMA_S_TransferComplete) DMATransferISR();
   return 0;
}
