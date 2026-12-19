// SPDX-License-Identifier: MIT

// Light pen from the TeensyROM+ (Fab 0.4 only: it needs full DMA).
//
// The VIC-II's light pen input LP is wired to CIA1 port B bit 4 (and control port 1's fire line),
//  not to the cartridge port.  So the TR takes the bus by DMA and, in the cycle the beam passes
//  the pen's position, writes CIA1's data direction register so that PB4 drives low.  The VIC
//  latches the beam position into $D013/$D014 and sets the light pen flag in $D019, exactly as a
//  pen held to the screen would, so unmodified light pen software reads it.  Two more writes put
//  the port back, all while the CPU is halted, so the CPU never sees PB4 low.
//
// What it costs the C64: one DMA hold a frame while the pen is down, from about 20 cycles before
//  the pen's line starts until its column, so at most about 80 uS.  Nothing while the pen is up.
//
// How it stays on the beam (LightPenMath.h has the numbers):
//  - a job, run inside isrPHI2 while /DMA is held (DMATransferISR hands it the bus), reads $D012
//    every cycle until it changes: that cycle is the first of a line, to the cycle;
//  - if the pen's line is this one, it counts on to the pen's column and strikes; if it is the
//    next, it waits on the bus for it; otherwise it releases the bus and leaves a countdown;
//  - the handler's CycleHndlr counts the countdown off, one PHI2 edge at a time, and starts the
//    next job about LightPen_LeadCycles before the pen's line;
//  - after a strike the job leaves the countdown for the same point a frame later.
//  Every strike re-syncs on $D012, so the countdown only has to land within its lead.
//
// Limits:
//  - one latch a frame, the VIC's own rule;
//  - X in 8-pixel steps ($D013 in steps of 4): a DMA write lands on a whole cycle;
//  - the CPU can't be on the bus while the VIC is, so on a bad line (BA low in cycles 12-54) the
//    visible part of the line can't take the write, and the strike moves to the next line: Y is
//    one line low on one line in eight of the text area.  Sprite fetches move it a few cycles;
//  - it only strikes while CIA1's DDRB is $00, so a program driving port B is left alone.  It
//    leaves PRB's latch at $00, the value the KERNAL leaves there.
//
// The pen's position comes from the USB mouse for now (left button = pen on the screen), as a
//  stand-in for a touch screen: LightPen_SetPen takes absolute positions, which is what a USB
//  touch panel (USBHost_t36's DigitizerController) would give.
//
// Dithering (off at start): strikes land 8 pixels apart, but $D013 counts 2 pixels.  With it on,
//  the job alternates between the strike cycles either side of the aim so that a program that
//  averages its reads gets the aim to 2 pixels (LightPenMath.h, LightPen_BaseD).
//
// Registers in IO1 at $DE00, so a test program can compare aim and latch:
//    +0  the $D013 value aimed at        +1  the line aimed at, low 8 bits
//    +2  bit 0 pen down, bit 1 the last strike was skipped (DDRB not $00), bit 2 the last job lost sync,
//        bit 3 dithering on; a write of bit 3 turns dithering on or off
//    +3  strikes, counting up            +4..+6  "TRL"

#include "LightPenJob.h"

void InitLightPen();
void IO1Hndlr_LightPen(uint8_t Address, bool R_Wn);
void PollLightPen();
void CycleLightPen(bool R_Wn);

stcIOHandlers IOHndlr_LightPen =
{
  "Light Pen (Mouse)",  //Name of handler
  &InitLightPen,        //Called once at handler startup
  &IO1Hndlr_LightPen,   //IO1 R/W handler
  NULL,                 //IO2 R/W handler
  NULL,                 //ROML Read handler, in addition to any ROM data sent
  NULL,                 //ROMH Read handler, in addition to any ROM data sent
  &PollLightPen,        //Polled in main routine
  &CycleLightPen,       //called at the end of EVERY c64 cycle
};

#define LightPen_RegAimX     0
#define LightPen_RegAimY     1
#define LightPen_RegStatus   2
#define LightPen_RegStrikes  3
#define LightPen_RegID       4
#define LightPen_StatDither  0x08
#define LightPen_CountsPerStep 2     // USB mouse counts per $D013 unit (2 pixels) or raster line
#define LightPen_RetrymS       20    // a job that lost sync is tried again a frame or so later

static const char LightPen_ID[] = "TRL";

static LightPenGeom LightPen_Geom;
// The aim, LightPen_PackAim: line, strike cycle and dither fraction in one load
static volatile uint32_t LightPen_Aim;
static volatile uint8_t  LightPen_AimX;            // what the aim should latch, for the registers
static volatile bool     LightPen_Down;
static volatile bool     LightPen_Dither;          // off at start; the test program's D key turns it on
static uint8_t           LightPen_DitherCarry;     // the job's error diffusion carry
static volatile bool     LightPen_Active;          // a job or a countdown is pending; the ISR clears it
static volatile uint32_t LightPen_CountdownCyc;    // PHI2 edges until the next job, 0 = none
static volatile uint8_t  LightPen_Status, LightPen_Strikes;
static int32_t  LightPen_MouseX, LightPen_MouseY;  // USB counts, from the centre of the range
static uint32_t LightPen_LastStartmS;

FASTRUN void LightPen_DMAJob();

// Starts a job if the bus is free.  ISR, or thread mode with interrupts masked.
FASTRUN static bool LightPen_StartJob()
{
   if (DMA_State != DMA_S_DisableReady) return false;
   DMAJob = &LightPen_DMAJob;
   DMA_AutoRun = true;
   DMA_State = DMA_S_StartAsynch;
   return true;
}

// Ends the job: release the bus at the next PHI2 low (isrPHI2's StartDisable), and either leave a
//  countdown or go idle.
FASTRUN static void LightPen_EndJob(uint32_t Countdown)
{
   DMAJob = NULL;
   DMA_AutoRun = false;
   LightPen_CountdownCyc = Countdown;
   LightPen_Active = (Countdown != 0);
   DMA_State = DMA_S_StartDisable;
}

// One PHI2 cycle on the bus at a fixed address, for LightPen_RunJob.  Drives nothing, and returns
//  false, when the VIC has BA low or the bus came back from it within the last three cycles
//  (DMATransferISR's same three-cycle skip).  Either way it returns with the cycle's PHI2 high
//  phase reached, so each call is one cycle.
struct LightPenDMABus
{
   uint8_t Settle = 3;  // the CPU may finish a write or two after /DMA: DMATransferISR skips three too

   FASTRUN bool Cycle(uint16_t Addr, bool Read, uint8_t &Data)
   {
      DMA_StartAddr = Addr;
      DMA_RnW = Read;
      DMA_FixC64Addr = DMA_ADDR_FIXED;
      while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling
      StartCycCnt = ARM_DWT_CYCCNT;
      bool Used = false;
      if (Settle) Settle--;
      else Used = DMAByte(&Data);
      if (!Used && !GP9_BA(ReadGPIO9)) Settle = 3;
      while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising
      return Used;
   }
};

// Run by DMATransferISR, inside isrPHI2, while /DMA is held.  Holds the ISR until it ends the job.
FASTRUN void LightPen_DMAJob()
{
   if (!GP9_BA(ReadGPIO9)) return;  // bus not available, as DMATransferISR: come back next cycle
   if (!LightPen_Down) { LightPen_EndJob(0); return; }  // lifted while the countdown ran

   LightPenDMABus Bus;
   const uint8_t Frac = LightPen_AimFrac(LightPen_Aim);  // 0 unless dithering
   const LightPenJobResult R = LightPen_RunJob(Bus, LightPen_Geom, LightPen_Aim, LightPen_Down,
                                               LightPen_DitherUp(LightPen_DitherCarry, Frac));
   if (R.Struck)
   {
      LightPen_Strikes++;
      LightPen_DitherCarry = LightPen_DitherCarry(LightPen_DitherCarry, Frac);
   }
   LightPen_Status = R.Status;
   LightPen_EndJob(R.Countdown);
}

// Every non-DMA PHI2 cycle while the handler is active
FASTRUN void CycleLightPen(bool R_Wn)
{
   uint32_t Countdown = LightPen_CountdownCyc;
   if (Countdown == 0) return;
   if (--Countdown == 0 && !LightPen_StartJob()) Countdown = 1;  // the bus is still being released: next cycle
   LightPen_CountdownCyc = Countdown;
}

// The first job of a press, from thread mode: masked so the ISR can't end a job between the test and the start
MASKEDRUN static void LightPen_StartFromThread()
{
   __disable_irq();
   if (!LightPen_Active && LightPen_StartJob()) LightPen_Active = true;
   __enable_irq();
}

// Absolute position in latch units: X in $D013 units unwrapped (LightPen_MinX is negative, the left
//  border before X wraps), Y as a raster line.  Down is the pen on the screen (a touch, or the
//  mouse's left button).  Thread mode.
FLASHMEM void LightPen_SetPen(bool Down, int32_t X, int32_t Y)
{
   const LightPenGeom &G = LightPen_Geom;
   if (X < LightPen_MinX(G)) X = LightPen_MinX(G);
   if (X > LightPen_MaxX(G)) X = LightPen_MaxX(G);
   const uint16_t Line = LightPen_ClampLine(G, Y);
   uint8_t D, Frac = 0;
   if (LightPen_Dither) D = LightPen_BaseD(G, (int16_t)X, Frac);
   else D = LightPen_StrikeD(G, (int16_t)X);
   LightPen_Aim = LightPen_PackAim(Line, D, Frac);
   LightPen_AimX = (uint8_t)((LightPen_LatchX(G, D) + Frac) % G.XWrap);
   LightPen_Down = Down;

   if (!Down || LightPen_Active || millis() - LightPen_LastStartmS < LightPen_RetrymS) return;
   LightPen_StartFromThread();
   LightPen_LastStartmS = millis();
}

FLASHMEM void InitLightPen()
{
   LightPen_Geom = (TimingVidTODClks & rvtcNTSC) ? LightPen_NTSC : LightPen_PAL;
   usbHostMouse.mouseDataClear();
   LightPen_MouseX = LightPen_MouseY = 0;
   LightPen_CountdownCyc = 0;
   LightPen_Active = false;
   LightPen_Status = 0;
   LightPen_Strikes = 0;
   LightPen_Dither = false;
   LightPen_DitherCarry = 0;
   LightPen_LastStartmS = millis() - LightPen_RetrymS;
   PollLightPen();
}

// The USB mouse as the pen: movement moves it from the middle of the screen, the left button presses it
FLASHMEM void PollLightPen()
{
   if (static_cast<USBHIDInput &>(usbHostMouse) && usbHostMouse.available())
   {
      NVIC_DISABLE_IRQ(IRQ_USBHS);
      asm volatile("dsb\n\tisb" ::: "memory");
      const int32_t X = usbHostMouse.getMouseX();
      const int32_t Y = usbHostMouse.getMouseY();
      const uint8_t Buttons = usbHostMouse.getButtons();
      usbHostMouse.mouseDataClear();
      asm volatile("" ::: "memory");
      NVIC_ENABLE_IRQ(IRQ_USBHS);
      LightPen_MouseX += X;
      LightPen_MouseY += Y;
      LightPen_Down = Buttons & 1;
   }
   else if (!static_cast<USBHIDInput &>(usbHostMouse)) LightPen_Down = false;

   const LightPenGeom &G = LightPen_Geom;
   const int32_t MidX = (LightPen_MinX(G) + LightPen_MaxX(G)) / 2, MidY = G.LinesPerFrame / 2;
   const int32_t HalfX = (LightPen_MaxX(G) - LightPen_MinX(G)) / 2, HalfY = G.LinesPerFrame / 2 - 2;
   const int32_t Per = LightPen_CountsPerStep;
   if (LightPen_MouseX >  HalfX * Per) LightPen_MouseX =  HalfX * Per;  // stop at the edge, as a pointer does
   if (LightPen_MouseX < -HalfX * Per) LightPen_MouseX = -HalfX * Per;
   if (LightPen_MouseY >  HalfY * Per) LightPen_MouseY =  HalfY * Per;
   if (LightPen_MouseY < -HalfY * Per) LightPen_MouseY = -HalfY * Per;
   LightPen_SetPen(LightPen_Down, MidX + LightPen_MouseX / Per, MidY + LightPen_MouseY / Per);
}

void IO1Hndlr_LightPen(uint8_t Address, bool R_Wn)
{
   if (!R_Wn)
   {  // the next PollLightPen re-aims with it
      if (Address == LightPen_RegStatus) LightPen_Dither = DataPortWaitRead() & LightPen_StatDither;
      return;
   }
   if (Address == LightPen_RegAimX) DataPortWriteWaitLog(LightPen_AimX);
   else if (Address == LightPen_RegAimY) DataPortWriteWaitLog((uint8_t)LightPen_AimLine(LightPen_Aim));
   else if (Address == LightPen_RegStatus) DataPortWriteWaitLog(LightPen_Status | (LightPen_Down ? LightPen_StatPenDown : 0) |
                                                                  (LightPen_Dither ? LightPen_StatDither : 0));
   else if (Address == LightPen_RegStrikes) DataPortWriteWaitLog(LightPen_Strikes);
   else if (Address >= LightPen_RegID && Address < LightPen_RegID + sizeof(LightPen_ID) - 1)
      DataPortWriteWaitLog(LightPen_ID[Address - LightPen_RegID]);
}
