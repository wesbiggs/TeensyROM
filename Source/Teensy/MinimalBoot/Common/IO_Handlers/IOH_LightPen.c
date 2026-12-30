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
//  - it only strikes while CIA1's DDRB is $00 (or holds the TR's own button press), so a program
//    driving port B is left alone.  It leaves PRB's latch at $00, the value the KERNAL leaves there.
//
// The button (saved, off by default): a real pen's button is on a joystick line of control port 1,
//  left (CIA1 PB2) or up (PB0), and pens differ in how software expects it used.  Three modes:
//  - left, or up: a few frames after the pen goes down (once the program has had a latch or two to
//    see where it is) the TR presses that line for LightPen_ButtonHoldmS, then lets go until the pen
//    goes down again.  A tap shorter than that still gets the whole press;
//  - left held: the TR holds left for as long as the pen is down, for software that takes a reading
//    only while the button is held.
//  It presses by DMA, the way it strikes: the line's DDRB bit set with PRB's bit at 0, then DDRB back
//  to $00 (LightPenJob.h).  While the pen is down the strike job sets it; while it is up a job of its
//  own does.
//
// One Special IO setting, USB Light Pen, takes the pen's position from either of two places, or both
//  (settings in EEPROM, eepAdLightPenFlags, and register +26):
//  - a USB touch panel (LightPenTouch.h) over the C64's picture, a touch holding the pen to the
//    screen where it lands.  Its position maps to the pen's through a two-touch calibration
//    (register +17), or until then the panel's whole range to the frame;
//  - a USB mouse, which moves the pen from the middle of the screen or the last touch, its left
//    button holding it to the screen.  Optionally the TR draws a pointer sprite for it (LightPenPointer.h).
//
// Dithering (saved, off by default): strikes land 8 pixels apart, but $D013 counts 2 pixels.  With it on,
//  the job alternates between the strike cycles either side of the aim so that a program that
//  averages its reads gets the aim to 2 pixels (LightPenMath.h, LightPen_BaseD).
//
// Registers in IO1 at $DE00, so a test program can compare aim and latch:
//    +0  the $D013 value aimed at        +1  the line aimed at, low 8 bits
//    +2  bit 0 pen down, bit 1 the last strike was skipped (DDRB not $00), bit 2 the last job lost sync,
//        bit 3 dithering on, bit 4 the TR is pressing the button; a write of bit 3 turns dithering on or off
//    +3  strikes, counting up            +4..+6  "TRL"
//  and, while the prototype is untested on hardware, what the jobs saw (each counts mod 256):
//    +7  jobs run       +8  last $D011 read     +9  last DDRB read   +10 last line synced, low 8 bits
//    +11 DMA_State now  +12 jobs that lost sync +13 strikes skipped  +14 jobs the thread started
//    +15 times a pending start was given up as stuck   +16 the lead, in lines
//    +17 calibration, for a touch panel: bits 0-1 the step (0 none, 1 or 2 waiting for a touch on
//        that target, which the aim shows), bit 5 a panel connected, bit 6 the touch screen on, bit 7
//        calibrated; writing 1 starts a calibration, 0 cancels it, forgets the saved one and goes back to
//        the panel's range.  A finished calibration is saved in EEPROM (eepAdTouchCal) and loaded at start
//    +18..+25 the calibration in panel units, 16 bits each, low byte first: the first touch's X and
//        Y, then the second's.  Until a calibration, the panel's range (its two corners)
//    +26 settings: bit 0 dithering, 1 touch screen off, 2 mouse off, 3 pointer on, bits 4-5 the button: 0 off,
//        1 left, 2 up, 3 left held while the pen is down (writable, saved);
//        bit 6 a mouse plugged in, bit 7 a panel plugged in     +27 the pointer's sprite, or $FF
//  The same goes to the TR's USB serial port once a second while the pen is down.

#include "LightPenJob.h"
#include "LightPenPointer.h"

void InitLightPen();
void IO1Hndlr_LightPen(uint8_t Address, bool R_Wn);
void PollLightPen();
void CycleLightPen(bool R_Wn);


stcIOHandlers IOHndlr_LightPen =
{
  "USB Light Pen",      //Name of handler, as Special IO shows it
  &InitLightPen,        //Called once at handler startup
  &IO1Hndlr_LightPen,   //IO1 R/W handler
  NULL,                 //IO2 R/W handler
  NULL,                 //ROML Read handler, in addition to any ROM data sent
  NULL,                 //ROMH Read handler, in addition to any ROM data sent
  &PollLightPen,        //Polled in main routine
  &CycleLightPen,       //called at the end of EVERY c64 cycle
};


// eepAdLightPenFlags, and register +26.  All clear (as a settings reset leaves them) is both inputs on,
//  no dithering and no pointer
#define LightPen_FlagDither  0x01   // dithering
#define LightPen_FlagNoTouch 0x02   // the touch screen is ignored
#define LightPen_FlagNoMouse 0x04   // the mouse is ignored
#define LightPen_FlagPointer 0x08   // a pointer sprite shows the aim while a mouse is plugged in
#define LightPen_FlagButton  0x30   // the button's mode, LightPen_Btn* << 4: the TR presses the pen's button on port 1
#define LightPen_BtnShift    4
#define LightPen_BtnOff      0
#define LightPen_BtnLeft     1      // left, a press a few frames after the pen goes down
#define LightPen_BtnUp       2      // up, the same
#define LightPen_BtnHeld     3      // left, held while the pen is down
#define LightPen_FlagsSaved  0x3f   // the bits kept in EEPROM
#define LightPen_FlagMouseIn 0x40   // register +26 only: a USB mouse is plugged in
#define LightPen_FlagPanelIn 0x80   // register +26 only: a touch panel is plugged in
#define LightPen_RegFlags    26
#define LightPen_RegPointer  27    // the pointer's sprite, 0-7, or $FF for none
#define LightPen_RegAimX     0
#define LightPen_RegAimY     1
#define LightPen_RegStatus   2
#define LightPen_RegStrikes  3
#define LightPen_RegID       4
#define LightPen_RegCal      17
#define LightPen_CalStepMask 0x03
#define LightPen_CalPanel    0x20
#define LightPen_CalTouch    0x40  // the touch screen is in use (not ignored)
#define LightPen_CalDone     0x80
#define LightPen_RegCalRaw   18    // 8 bytes
#define LightPen_StatDither  0x08
#define LightPen_StatButton  0x10   // register +2: the TR is pressing the button
#define LightPen_ButtonAfterStrikes 2    // strikes after the pen goes down before the button is pressed
#define LightPen_ButtonHoldmS       100  // how long a press lasts: about 6 frames
#define LightPen_CountsPerStep 2     // USB mouse counts per $D013 unit (2 pixels) or raster line
#define LightPen_RetrymS       20    // a job that lost sync is tried again a frame or so later

static const char LightPen_ID[] = "TRL";

struct LightPenDiag
{
   uint8_t Jobs, HiByte, DDRB, SyncLow, NoSync, Skipped, Starts, Stuck;
};
static volatile LightPenDiag LightPen_Diag;
static volatile uint32_t LightPen_LastJobmS;  // when a job last ran, for the stuck check
#define LightPen_StuckmS       100   // a start that no job has followed in this long is given up

static LightPenGeom LightPen_Geom;
// The aim, LightPen_PackAim: line, strike cycle and dither fraction in one load
static volatile uint32_t LightPen_Aim;
static volatile uint8_t  LightPen_AimX;            // what the aim should latch, for the registers
static volatile bool     LightPen_Down;
static volatile bool     LightPen_Dither;          // saved in EEPROM (eepAdLightPenFlags); Light Pen Setup's D key toggles it
static volatile uint8_t  LightPen_Flags;           // the other saved settings: LightPen_FlagNoTouch, NoMouse, Pointer
static uint8_t           LightPen_FlagsInEEP;      // what EEPROM holds, dithering included
static bool              LightPen_MouseDown, LightPen_TouchDown;
static int32_t           LightPen_PenX, LightPen_PenY;  // the aim before it is rounded to a strike, for the pointer
static uint8_t           LightPen_Carry;           // the job's error diffusion carry
// How many lines before the pen's line to ask for the bus: the safe DMA start can come lines later
//  than asked, in a read-only loop at the next bad line, sprite fetch or interrupt.  A start that
//  came after the pen's line doubles it; a run of starts that all came early shortens it.
static LightPenLeads     LightPen_Leads;
static volatile bool     LightPen_Counted;         // this job came from a countdown, not the thread's first ask
static volatile bool     LightPen_Active;          // a job or a countdown is pending; the ISR clears it
static volatile uint32_t LightPen_CountdownCyc;    // PHI2 edges until the next job, 0 = none
// The button: what thread mode wants (LightPen_PB2 pressed, or 0), and what the last job left
static volatile uint8_t  LightPen_ButtonWant, LightPen_ButtonOurs;
enum LightPenButtonStep : uint8_t { LightPen_BtnIdle, LightPen_BtnWaiting, LightPen_BtnPressing, LightPen_BtnDone };
static LightPenButtonStep LightPen_BtnStep;
static uint8_t            LightPen_BtnStrikes;     // LightPen_Strikes when the pen went down
static uint32_t           LightPen_BtnFrommS;      // when the press began
static bool               LightPen_BtnWasDown;
// A job that has asked for the bus waits here, in CycleLightPen, for a cycle where taking it can't
//  cut off a CPU write, and counts the cycles it waited (LightPen_StartLate)
static volatile bool     LightPen_WantBus;
static volatile uint32_t LightPen_WaitCyc;
static volatile uint8_t  LightPen_Status, LightPen_Strikes;
static int32_t  LightPen_MouseX, LightPen_MouseY;  // USB counts, from the centre of the range
// The touch panel
static LightPenTouchCal LightPen_Cal;              // panel units to the pen's
static bool             LightPen_CalSet;           // the calibration came from touches, not the panel's range
static uint8_t          LightPen_CalStep;          // 0 none, 1 or 2 waiting for that target's touch
static volatile int8_t  LightPen_CalRequest = -1;  // a write to +17 waiting for thread mode, -1 none
static bool             LightPen_TouchWasDown;
static volatile bool    LightPen_PanelSeen;        // a touch panel is connected, for register +17
static volatile bool    LightPen_MouseSeen;        // a USB mouse is connected, for register +26
static volatile uint8_t LightPen_CalBytes[8];      // LightPen_Cal's panel points, for registers +18..+25
static uint8_t          LightPen_Saved[4];         // the calibration from EEPROM, for when the panel's range is known
static bool             LightPen_SavedWaiting;     // LightPen_Saved is still to be applied
static int32_t          LightPen_Range[4];         // the panel's range: min X, max X, min Y, max Y
static uint8_t          LightPen_CalToSave[4];     // a calibration for EEPROM, when the bus is quiet
static bool             LightPen_CalSaveWaiting;
static int32_t          LightPen_TouchX, LightPen_TouchY;  // the panel's last position
static uint32_t LightPen_LastStartmS;

FASTRUN void LightPen_DMAJob();
FASTRUN void LightPen_PtrJob();

// Asks for the bus for a job if it is free.  ISR, or thread mode with interrupts masked.
//
//  Not with DMA_S_StartAsynch: in a read-only loop it asserts after 5000 reads, and the cycle after
//  the last of them can be a CPU write (an interrupt's pushes, or the store after a polling loop),
//  which the 6510 makes even with /DMA held and so loses: the likely reason a C64 running the light
//  pen test fell to READY now and then.  CycleLightPen hands the start over to isrPHI2 only in a write cycle (it
//  asserts at the read after it) or a read with BA low (the CPU is already halted on it).
FASTRUN static bool LightPen_StartJob()
{
   if (DMA_State != DMA_S_DisableReady) return false;
   DMAJob = &LightPen_DMAJob;
   DMA_AutoRun = true;
   LightPen_WaitCyc = 0;
   LightPen_WantBus = true;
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
//  false, when the VIC has BA low or gave the bus back in the cycle before (LightPen_SettleAfterBA).  Either way it returns with the cycle's PHI2 high
//  phase reached, so each call is one cycle.
struct LightPenDMABus
{
   uint8_t Settle = 3;  // the CPU may finish a write or two after /DMA: DMATransferISR skips three too
   uint16_t Cycles = 0; // cycles used, for a countdown that has to subtract work done after the strike

   FASTRUN bool Cycle(uint16_t Addr, bool Read, uint8_t &Data)
   {
      DMA_StartAddr = Addr;
      DMA_RnW = Read;
      DMA_FixC64Addr = DMA_ADDR_FIXED;
      while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling
      StartCycCnt = ARM_DWT_CYCCNT;
      Cycles++;
      bool Used = false;
      if (Settle) Settle--;
      else Used = DMAByte(&Data);
      if (!Used && !GP9_BA(ReadGPIO9)) Settle = LightPen_SettleAfterBA;
      while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising
      return Used;
   }

   FASTRUN void Idle()
   {
      while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling
      StartCycCnt = ARM_DWT_CYCCNT;
      Cycles++;
      WaitUntil_nS(nS_DMABAWait);
      if (!GP9_BA(ReadGPIO9)) Settle = LightPen_SettleAfterBA;
      else if (Settle) Settle--;
      while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising
   }
};


// The pointer sprite (LightPen_FlagPointer, while a mouse is plugged in): LightPenPointer.h
static LightPenPointer LightPen_Ptr;
static uint32_t        LightPen_PtrLastmS;   // thread: when it last asked for an update
#define LightPen_PtrEverymS  20              // how often an unmoved pointer is checked, while the pen is up

// A bus job for the pointer alone, while the pen is up
FASTRUN void LightPen_PtrJob()
{
   if (!GP9_BA(ReadGPIO9)) return;  // bus not available, as DMATransferISR: come back next cycle
   LightPenDMABus Bus;
   LightPen_PtrUpdate(Bus, LightPen_Ptr);
   LightPen_EndJob(0);
}

// Run by DMATransferISR, inside isrPHI2, while /DMA is held.  Holds the ISR until it ends the job.
FASTRUN void LightPen_DMAJob()
{
   if (!GP9_BA(ReadGPIO9)) return;  // bus not available, as DMATransferISR: come back next cycle
   if (!LightPen_Down)
   {  // lifted while the countdown ran, or a job for the button alone
      const uint8_t Want = LightPen_ButtonWant;
      if (Want != LightPen_ButtonOurs)
      {
         LightPenDMABus Bus;
         uint8_t Seen;
         LightPen_ButtonOurs = LightPen_SetButton(Bus, Want, LightPen_ButtonOurs, Seen);
         if (Seen != 0xFF) LightPen_Diag.DDRB = Seen;
      }
      LightPen_EndJob(0);
      return;
   }

   LightPen_Diag.Jobs++;
   LightPenDMABus Bus;
   const uint32_t Aim = LightPen_Aim;
   const uint8_t Frac = LightPen_AimFrac(Aim);  // 0 unless dithering
   LightPenLead &Lead = LightPen_LeadFor(LightPen_Leads, LightPen_AimLine(Aim));
   const uint16_t LeadLines = Lead.Lines;
   const uint8_t AimD = LightPen_AimD(Aim);
   const LightPenJobResult R = LightPen_RunJob(Bus, LightPen_Geom, LightPen_Aim, LightPen_Down,
                                               LightPen_DitherUp(LightPen_Carry, Frac), LeadLines,
                                               LightPen_ButtonWant, LightPen_ButtonOurs);
   LightPen_ButtonOurs = R.Button;
   // a job that found no clean line start before the pen's line (sprites fetched across every line
   //  start it saw) also wants to start earlier
   if (LightPen_Counted)
   {
      const uint32_t Waited = LightPen_WaitCyc;
      LightPen_AdaptLead(Lead, (R.Status & LightPen_StatNoSync) || R.SyncLate ||
                               LightPen_StartLate(LightPen_Geom, Waited, LeadLines, AimD),
                         R.Struck, LightPen_LeadRoom(LightPen_Geom, Waited, R.Early));
   }
   if (R.Struck)
   {
      LightPen_Strikes++;
      LightPen_Carry = LightPen_DitherCarry(LightPen_Carry, Frac);
   }
   LightPen_Status = R.Status;
   LightPen_Diag.HiByte = R.HiByte;
   LightPen_Diag.DDRB = R.DDRB;
   LightPen_Diag.SyncLow = (uint8_t)R.SyncLine;
   if (R.Status & LightPen_StatNoSync) LightPen_Diag.NoSync++;
   if (R.Status & LightPen_StatSkipped) LightPen_Diag.Skipped++;
   LightPen_LastJobmS = millis();
   // the countdown is to the aim as it stands now, which may be in another band
   const uint16_t NextLead = LightPen_LeadFor(LightPen_Leads, LightPen_AimLine(LightPen_Aim)).Lines;
   uint32_t Countdown = LightPen_Relead(LightPen_Geom, R.Countdown, LeadLines, NextLead);
   if (Countdown && (LightPen_Ptr.Wanted || LightPen_Ptr.Sprite != LightPen_PtrNone))
   {  // the pointer moves with the pen, after the strike; the countdown runs from the job's end
      const uint16_t Before = Bus.Cycles;
      LightPen_PtrUpdate(Bus, LightPen_Ptr);
      const uint16_t Used = Bus.Cycles - Before;
      Countdown = Countdown > Used ? Countdown - Used : 1;
   }
   LightPen_EndJob(Countdown);
}

// Every non-DMA PHI2 cycle while the handler is active
FASTRUN void CycleLightPen(bool R_Wn)
{
   if (LightPen_WantBus)
   {
      LightPen_WaitCyc++;
      if (DMA_State != DMA_S_DisableReady) return;  // another DMA user has the bus: wait it out
      if (!R_Wn) DMA_State = DMA_S_StartAsynch_Wait_LWr;  // a write: isrPHI2 asserts at the read after it
      else if (!GP9_BA(ReadGPIO9)) DMA_State = DMA_S_StartAsynch;  // BA low on a read: it asserts now
      else return;
      LightPen_WantBus = false;
      return;
   }
   uint32_t Countdown = LightPen_CountdownCyc;
   if (Countdown == 0) return;
   if (--Countdown == 0)
   {
      if (LightPen_StartJob()) LightPen_Counted = true;
      else Countdown = 1;  // the bus is still being released: next cycle
   }
   LightPen_CountdownCyc = Countdown;
}

// The first job of a press, from thread mode: masked so the ISR can't end a job between the test and the start
MASKEDRUN static void LightPen_StartFromThread()
{
   __disable_irq();
   if (!LightPen_Active && LightPen_StartJob())
   {
      LightPen_Active = true;
      LightPen_Counted = false;
      LightPen_Diag.Starts++;
   }
   __enable_irq();
}

// A pointer update from thread mode, while no strike job is pending: masked as LightPen_StartFromThread
MASKEDRUN static void LightPen_PtrFromThread()
{
   __disable_irq();
   if (!LightPen_Active && DMA_State == DMA_S_DisableReady)
   {
      DMAJob = &LightPen_PtrJob;
      DMA_AutoRun = true;
      LightPen_WaitCyc = 0;
      LightPen_WantBus = true;
      LightPen_Active = true;
      LightPen_Counted = false;
   }
   __enable_irq();
}

// A job for the button alone, from thread mode, while the pen is up: masked as LightPen_StartFromThread.
//  LightPen_DMAJob, with the pen up, only sets the button.
MASKEDRUN static void LightPen_ButtonFromThread()
{
   __disable_irq();
   if (!LightPen_Active && !LightPen_Down && LightPen_StartJob())
   {
      LightPen_Active = true;
      LightPen_Counted = false;
   }
   __enable_irq();
}

// A start that never became a job (the DMA never asserted) would leave Active set with no
//  countdown, and no job would ever start again.  Give it up, from thread mode, masked.
MASKEDRUN static void LightPen_GiveUpStuck()
{
   __disable_irq();
   if (LightPen_Active && LightPen_CountdownCyc == 0 && (DMAJob == &LightPen_DMAJob || DMAJob == &LightPen_PtrJob) &&
       DMA_State != DMA_S_TransferExecuting)
   {
      LightPen_WantBus = false;
      DMAJob = NULL;
      DMA_AutoRun = false;
      if (DMA_State > DMA_S_BeginStartStates) DMA_State = DMA_S_DisableReady;  // never asserted
      LightPen_Active = false;
      LightPen_Diag.Stuck++;
   }
   __enable_irq();
}

// The handler is being switched away from: drop a start still asking for the bus, and its job hook,
//  so neither takes over the next DMA user's transfer.  A job already started ends itself.
MASKEDRUN void LightPen_Stop()
{
   __disable_irq();
   LightPen_WantBus = false;
   LightPen_CountdownCyc = 0;
   if ((DMAJob == &LightPen_DMAJob || DMAJob == &LightPen_PtrJob) && DMA_State != DMA_S_TransferExecuting)
   {
      if (DMA_State > DMA_S_BeginStartStates) DMA_State = DMA_S_DisableReady;  // never asserted
      if (DMA_State == DMA_S_DisableReady)
      {
         DMAJob = NULL;
         DMA_AutoRun = false;
      }
   }
   LightPen_Active = false;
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
   LightPen_PenX = X;
   LightPen_PenY = Line;
   uint8_t D, Frac = 0;
   if (LightPen_Dither) D = LightPen_BaseD(G, (int16_t)X, Frac);
   else D = LightPen_StrikeD(G, (int16_t)X);
   LightPen_Aim = LightPen_PackAim(Line, D, Frac);
   LightPen_AimX = (uint8_t)((LightPen_StrikeX(G, D) + Frac) % G.XWrap);
   LightPen_Down = Down;

   if (Down && LightPen_Active && millis() - LightPen_LastJobmS > LightPen_StuckmS &&
       millis() - LightPen_LastStartmS > LightPen_StuckmS) LightPen_GiveUpStuck();
   if (!Down || LightPen_Active || millis() - LightPen_LastStartmS < LightPen_RetrymS) return;
   LightPen_StartFromThread();
   LightPen_LastStartmS = millis();
}

FLASHMEM static void InitLightPenShared();

// The saved calibration (4 bytes, see LightPen_TouchCalToBytes) is a share of the panel's range, so
//  it waits for the panel to report that range before it is used
FLASHMEM static void LightPen_SaveCal(const LightPenTouchCal *C)
{
   uint8_t B[4] = { 0, 0, 0, 0 };
   if (C) LightPen_TouchCalToBytes(*C, LightPen_Range[0], LightPen_Range[1], LightPen_Range[2], LightPen_Range[3], B);
   memcpy(LightPen_CalToSave, B, sizeof B);
   LightPen_CalSaveWaiting = true;
}

// A flash write holds off interrupts, the PHI2 one too, so EEPROM is written only while no bus job
//  is pending or wanted and the pen is up
FLASHMEM static void LightPen_SaveWaiting()
{
   if (LightPen_Down || LightPen_Active || LightPen_WantBus || LightPen_ButtonWant != LightPen_ButtonOurs) return;
   if (LightPen_CalSaveWaiting)
   {
      LightPen_CalSaveWaiting = false;
      EEPROM.put(eepAdTouchCal, LightPen_CalToSave);
   }
   const uint8_t Flags = (LightPen_Flags & ~LightPen_FlagDither) | (LightPen_Dither ? LightPen_FlagDither : 0);
   if (Flags != LightPen_FlagsInEEP)
   {
      LightPen_FlagsInEEP = Flags;
      EEPROM.write(eepAdLightPenFlags, (EEPROM.read(eepAdLightPenFlags) & ~LightPen_FlagsSaved) | Flags);
   }
}

// The calibration's two panel points, as the C64 reads them
FLASHMEM static void LightPen_PublishCal()
{
   const int32_t V[4] = { LightPen_Cal.RawX[0], LightPen_Cal.RawY[0], LightPen_Cal.RawX[1], LightPen_Cal.RawY[1] };
   for (uint8_t i = 0; i < 4; i++)
   {
      const uint16_t U = (uint16_t)(V[i] < 0 ? 0 : V[i] > 0xFFFF ? 0xFFFF : V[i]);
      LightPen_CalBytes[i * 2] = U & 0xFF;
      LightPen_CalBytes[i * 2 + 1] = U >> 8;
   }
}

FLASHMEM static void InitLightPenShared()
{
   LightPen_Geom = (TimingVidTODClks & rvtcNTSC) ? LightPen_NTSC : LightPen_PAL;
   usbHostMouse.mouseDataClear();
   LightPen_MouseX = LightPen_MouseY = 0;
   LightPen_CountdownCyc = 0;
   LightPen_WantBus = false;
   LightPen_Active = false;
   LightPen_Status = 0;
   LightPen_Strikes = 0;
   LightPen_FlagsInEEP = EEPROM.read(eepAdLightPenFlags) & LightPen_FlagsSaved;
   LightPen_Dither = LightPen_FlagsInEEP & LightPen_FlagDither;
   LightPen_Flags = LightPen_FlagsInEEP & ~LightPen_FlagDither;
   LightPen_MouseDown = LightPen_TouchDown = false;
   LightPen_ButtonWant = LightPen_ButtonOurs = 0;
   LightPen_BtnStep = LightPen_BtnIdle;
   LightPen_BtnWasDown = false;
   LightPen_Ptr.Wanted = false;
   LightPen_Ptr.Sprite = LightPen_PtrNone;
   LightPen_Ptr.Dirty = false;
   LightPen_Ptr.Updates = 0;
   LightPen_PtrLastmS = millis();
   LightPen_CalSaveWaiting = false;
   LightPen_Carry = 0;
   LightPen_Leads = LightPenLeads();
   LightPen_Counted = false;
   LightPen_Diag.Jobs = LightPen_Diag.HiByte = LightPen_Diag.SyncLow = LightPen_Diag.NoSync = 0;
   LightPen_Diag.Skipped = LightPen_Diag.Starts = LightPen_Diag.Stuck = 0;
   LightPen_Diag.DDRB = 0xFF;
   LightPen_LastJobmS = millis();
   LightPen_LastStartmS = millis() - LightPen_RetrymS;
   LightPen_CalSet = false;
   LightPen_CalStep = 0;
   LightPen_CalRequest = -1;
   LightPen_TouchWasDown = false;
   LightPen_TouchX = LightPen_TouchY = 0;
   LightPen_PanelSeen = false;
   LightPen_Cal = LightPen_TouchDefault(LightPen_Geom, 0, 1, 0, 1);  // until the panel reports its range
   LightPen_Range[0] = LightPen_Range[2] = 0;
   LightPen_Range[1] = LightPen_Range[3] = 1;
   EEPROM.get(eepAdTouchCal, LightPen_Saved);
   LightPen_SavedWaiting = LightPen_TouchBytesSaved(LightPen_Saved);
   LightPen_CalSet = LightPen_SavedWaiting;   // shown as calibrated; used once the panel reports its range
   LightPen_PublishCal();
   usbHostTouch.Clear();
}

FLASHMEM void InitLightPen()
{
   InitLightPenShared();
   PollLightPen();
}

// The USB mouse as the pen: movement moves it from the middle of the screen, or from the last touch,
//  and the left button presses it
FLASHMEM static void LightPen_FromMouse(bool &Down, int32_t &X, int32_t &Y)
{
   Down = LightPen_MouseDown;
   if (static_cast<USBHIDInput &>(usbHostMouse) && usbHostMouse.available())
   {
      NVIC_DISABLE_IRQ(IRQ_USBHS);
      asm volatile("dsb\n\tisb" ::: "memory");
      const int32_t MX = usbHostMouse.getMouseX();
      const int32_t MY = usbHostMouse.getMouseY();
      const uint8_t Buttons = usbHostMouse.getButtons();
      usbHostMouse.mouseDataClear();
      asm volatile("" ::: "memory");
      NVIC_ENABLE_IRQ(IRQ_USBHS);
      LightPen_MouseX += MX;
      LightPen_MouseY += MY;
      Down = Buttons & 1;
   }
   else if (!static_cast<USBHIDInput &>(usbHostMouse)) Down = false;
   LightPen_MouseDown = Down;

   const LightPenGeom &G = LightPen_Geom;
   const int32_t MidX = (LightPen_MinX(G) + LightPen_MaxX(G)) / 2, MidY = G.LinesPerFrame / 2;
   const int32_t HalfX = (LightPen_MaxX(G) - LightPen_MinX(G)) / 2, HalfY = G.LinesPerFrame / 2 - 2;
   const int32_t Per = LightPen_CountsPerStep;
   if (LightPen_MouseX >  HalfX * Per) LightPen_MouseX =  HalfX * Per;  // stop at the edge, as a pointer does
   if (LightPen_MouseX < -HalfX * Per) LightPen_MouseX = -HalfX * Per;
   if (LightPen_MouseY >  HalfY * Per) LightPen_MouseY =  HalfY * Per;
   if (LightPen_MouseY < -HalfY * Per) LightPen_MouseY = -HalfY * Per;
   X = MidX + LightPen_MouseX / Per;
   Y = MidY + LightPen_MouseY / Per;
}

// The touch panel as the pen: a touch holds it to the screen where it lands.  While calibrating,
//  the pen sits on the target (the test program's aim cross shows it) and a touch's release records
//  where the panel saw it.
FLASHMEM static void LightPen_FromPanel(bool &Down, int32_t &X, int32_t &Y)
{
   Down = LightPen_TouchDown;
   const bool Connected = static_cast<USBHIDInput &>(usbHostTouch);
   const bool Present = usbHostTouch.Present();   // the host's touches too (MouseInputCommand)
   if (usbHostTouch.Available())
   {
      NVIC_DISABLE_IRQ(IRQ_USBHS);
      asm volatile("dsb\n\tisb" ::: "memory");
      Down = usbHostTouch.Down;
      const int32_t RX = usbHostTouch.X, RY = usbHostTouch.Y;
      const int32_t MinX = usbHostTouch.MinX, MaxX = usbHostTouch.MaxX;
      const int32_t MinY = usbHostTouch.MinY, MaxY = usbHostTouch.MaxY;
      usbHostTouch.Clear();
      asm volatile("" ::: "memory");
      NVIC_ENABLE_IRQ(IRQ_USBHS);
      if (MaxX > MinX && MaxY > MinY)
      {
         LightPen_TouchX = RX;
         LightPen_TouchY = RY;
         LightPen_Range[0] = MinX; LightPen_Range[1] = MaxX;
         LightPen_Range[2] = MinY; LightPen_Range[3] = MaxY;
         if (LightPen_SavedWaiting)
         {
            LightPen_SavedWaiting = false;
            LightPenTouchCal Saved;
            LightPen_CalSet = LightPen_TouchCalFromBytes(LightPen_Geom, LightPen_Saved, MinX, MaxX, MinY, MaxY, Saved);
            if (LightPen_CalSet) LightPen_Cal = Saved;
         }
         if (!LightPen_CalSet) LightPen_Cal = LightPen_TouchDefault(LightPen_Geom, MinX, MaxX, MinY, MaxY);
         LightPen_PublishCal();
      }
   }
   if (!Present) Down = false;
   LightPen_TouchDown = Down;
   LightPen_PanelSeen = Connected;

   const int8_t Request = LightPen_CalRequest;
   if (Request >= 0)
   {
      LightPen_CalRequest = -1;
      LightPen_CalStep = Request ? 1 : 0;
      if (!Request)
      {  // back to the panel's range; the next report sets it
         LightPen_CalSet = false;
         LightPen_SavedWaiting = false;
         LightPen_Cal = LightPen_TouchDefault(LightPen_Geom, LightPen_Range[0], LightPen_Range[1],
                                              LightPen_Range[2], LightPen_Range[3]);
         LightPen_PublishCal();
         LightPen_SaveCal(NULL);
      }
   }

   if (LightPen_CalStep)
   {
      int16_t TX, TY;
      LightPen_TouchTarget(LightPen_Geom, LightPen_CalStep - 1, TX, TY);
      if (LightPen_TouchWasDown && !Down)
      {  // released on the target: that is where the panel puts it
         static LightPenTouchCal Taken;
         const uint8_t N = LightPen_CalStep - 1;
         Taken.RawX[N] = LightPen_TouchX;
         Taken.RawY[N] = LightPen_TouchY;
         Taken.PenX[N] = TX;
         Taken.PenY[N] = TY;
         if (N == 0) LightPen_CalStep = 2;
         else
         {
            if (LightPen_TouchCalUsable(Taken))
            {
               LightPen_Cal = Taken;
               LightPen_CalSet = true;
               LightPen_PublishCal();
               LightPen_SaveCal(&Taken);
            }
            LightPen_CalStep = 0;
         }
         LightPen_TouchTarget(LightPen_Geom, LightPen_CalStep ? LightPen_CalStep - 1 : 0, TX, TY);
      }
      LightPen_TouchWasDown = Down;
      X = TX;
      Y = TY;
      return;
   }
   LightPen_TouchWasDown = Down;
   LightPen_TouchToPen(LightPen_Cal, LightPen_TouchX, LightPen_TouchY, X, Y);
}

// The mouse goes on from where the pen is (after a touch, from there)
FLASHMEM static void LightPen_MouseTo(int32_t X, int32_t Y)
{
   const LightPenGeom &G = LightPen_Geom;
   LightPen_MouseX = (X - (LightPen_MinX(G) + LightPen_MaxX(G)) / 2) * LightPen_CountsPerStep;
   LightPen_MouseY = (Y - G.LinesPerFrame / 2) * LightPen_CountsPerStep;
}

// Where the pointer sprite goes for the aim: its tip on the pen (sprite X is twice the latch's X)
FLASHMEM static void LightPen_PtrAim(uint16_t &PX, uint8_t &PY)
{
   int32_t X = LightPen_PenX;
   if (X < 0) X += LightPen_Geom.XWrap;
   PX = (uint16_t)((X * 2) & 0x1ff);
   PY = (uint8_t)LightPen_PenY;
}

// The button, by mode (LightPen_Btn*).  Left or up: pressed LightPen_ButtonAfterStrikes strikes after
//  the pen goes down, for LightPen_ButtonHoldmS, then let go until the pen goes down again; a tap that
//  lifts before then, but after a strike, still gets the whole press.  Left held: pressed while the pen
//  is down (from its first strike, as the strike job sets it).  Thread mode.
FLASHMEM static void LightPen_Button(bool Down, uint8_t Mode)
{
   const bool Rose = Down && !LightPen_BtnWasDown;
   LightPen_BtnWasDown = Down;
   const uint8_t Since = (uint8_t)(LightPen_Strikes - LightPen_BtnStrikes);
   const bool On = Mode == LightPen_BtnLeft || Mode == LightPen_BtnUp;
   if (!On) LightPen_BtnStep = LightPen_BtnIdle;
   else if (Rose && LightPen_BtnStep != LightPen_BtnPressing)
   {
      LightPen_BtnStep = LightPen_BtnWaiting;
      LightPen_BtnStrikes = LightPen_Strikes;
   }
   else if (LightPen_BtnStep == LightPen_BtnWaiting && (Since >= LightPen_ButtonAfterStrikes || (!Down && Since)))
   {
      LightPen_BtnStep = LightPen_BtnPressing;
      LightPen_BtnFrommS = millis();
   }
   else if (LightPen_BtnStep == LightPen_BtnWaiting && !Down) LightPen_BtnStep = LightPen_BtnIdle;  // no strike came
   else if (LightPen_BtnStep == LightPen_BtnPressing && millis() - LightPen_BtnFrommS >= LightPen_ButtonHoldmS)
      LightPen_BtnStep = Down ? LightPen_BtnDone : LightPen_BtnIdle;
   else if (LightPen_BtnStep == LightPen_BtnDone && !Down) LightPen_BtnStep = LightPen_BtnIdle;
   if (Mode == LightPen_BtnHeld) LightPen_ButtonWant = Down ? LightPen_PB2 : 0;
   else LightPen_ButtonWant = (LightPen_BtnStep == LightPen_BtnPressing) ?
                              (Mode == LightPen_BtnUp ? LightPen_PB0 : LightPen_PB2) : 0;

   // while the pen is down the strike job sets it; while it is up, a job of its own
   if (LightPen_Down || LightPen_ButtonWant == LightPen_ButtonOurs) return;
   if (LightPen_Active && DMAJob == &LightPen_DMAJob && millis() - LightPen_LastStartmS > LightPen_StuckmS &&
       millis() - LightPen_LastJobmS > LightPen_StuckmS) LightPen_GiveUpStuck();
   else if (!LightPen_Active)
   {
      LightPen_ButtonFromThread();
      LightPen_LastStartmS = millis();
   }
}

FLASHMEM void PollLightPen()
{
   const uint8_t Flags = LightPen_Flags;
   bool TouchDown, MouseDown, Down;
   int32_t TX, TY, MX, MY, X, Y;
   LightPen_FromPanel(TouchDown, TX, TY);  // always: it takes the panel's reports and a calibration request
   LightPen_FromMouse(MouseDown, MX, MY);
   const bool UseTouch = !(Flags & LightPen_FlagNoTouch) || LightPen_CalStep;
   const bool UseMouse = !(Flags & LightPen_FlagNoMouse);
   const bool MouseIn = static_cast<USBHIDInput &>(usbHostMouse);
   LightPen_MouseSeen = MouseIn;
   if (UseTouch && (TouchDown || LightPen_CalStep || !UseMouse || !MouseIn))
   {  // a touch, or a calibration, holds the pen where it is; the mouse goes on from there
      Down = TouchDown;
      X = TX;
      Y = TY;
      if (TouchDown || LightPen_CalStep) LightPen_MouseTo(X, Y);
   }
   else if (UseMouse)
   {
      Down = MouseDown;
      X = MX;
      Y = MY;
   }
   else
   {
      Down = false;
      X = LightPen_PenX;
      Y = LightPen_PenY;
   }
   LightPen_SetPen(Down, X, Y);
   LightPen_Button(Down && !LightPen_CalStep, (Flags & LightPen_FlagButton) >> LightPen_BtnShift);

   // the pointer: asked for, and a mouse to move it
   const bool Want = (Flags & LightPen_FlagPointer) && UseMouse && MouseIn;
   uint16_t PX;
   uint8_t PY;
   LightPen_PtrAim(PX, PY);
   if (Want != LightPen_Ptr.Wanted || PX != LightPen_Ptr.X || PY != LightPen_Ptr.Y)
   {
      LightPen_Ptr.X = PX;
      LightPen_Ptr.Y = PY;
      LightPen_Ptr.Wanted = Want;
      LightPen_Ptr.Dirty = true;
   }
   if ((Want || LightPen_Ptr.Sprite != LightPen_PtrNone) && !LightPen_Down)
   {  // while the pen is down the strike job moves it
      if (LightPen_Active && DMAJob == &LightPen_PtrJob && millis() - LightPen_PtrLastmS > LightPen_StuckmS)
         LightPen_GiveUpStuck();
      else if (!LightPen_Active && (LightPen_Ptr.Dirty || millis() - LightPen_PtrLastmS >= LightPen_PtrEverymS))
      {
         LightPen_PtrFromThread();
         LightPen_PtrLastmS = millis();
      }
   }
   LightPen_SaveWaiting();
   const LightPenGeom &G = LightPen_Geom;

   static uint32_t LastLogmS;
   if (LightPen_Down && millis() - LastLogmS >= 1000)
   {
      LastLogmS = millis();
      Serial.printf(PSTR("LightPen: %s jobs %u starts %u strikes %u nosync %u skipped %u stuck %u"
                         " d011 %02x ddrb %02x sync %02x dma %u aim %lu,%u status %02x lead %u\n"),
                    G.CyclesPerLine == 63 ? "PAL" : "NTSC", LightPen_Diag.Jobs, LightPen_Diag.Starts,
                    LightPen_Strikes, LightPen_Diag.NoSync, LightPen_Diag.Skipped, LightPen_Diag.Stuck,
                    LightPen_Diag.HiByte, LightPen_Diag.DDRB, LightPen_Diag.SyncLow, DMA_State,
                    (unsigned long)LightPen_AimLine(LightPen_Aim), LightPen_AimD(LightPen_Aim), LightPen_Status,
                    LightPen_LeadFor(LightPen_Leads, LightPen_AimLine(LightPen_Aim)).Lines);
      if (LightPen_PanelSeen)
         Serial.printf(PSTR("LightPen touch: panel %ld,%ld of %ld-%ld,%ld-%ld, %s\n"),
                       (long)LightPen_TouchX, (long)LightPen_TouchY, (long)usbHostTouch.MinX, (long)usbHostTouch.MaxX,
                       (long)usbHostTouch.MinY, (long)usbHostTouch.MaxY, LightPen_CalSet ? "calibrated" : "panel range");
   }
}

void IO1Hndlr_LightPen(uint8_t Address, bool R_Wn)
{
   if (!R_Wn)
   {  // the next PollLightPen re-aims with it
      if (Address == LightPen_RegStatus) LightPen_Dither = DataPortWaitRead() & LightPen_StatDither;
      else if (Address == LightPen_RegFlags)
      {
         const uint8_t V = DataPortWaitRead();
         LightPen_Dither = V & LightPen_FlagDither;
         LightPen_Flags = V & LightPen_FlagsSaved & ~LightPen_FlagDither;
      }
      else if (Address == LightPen_RegCal) LightPen_CalRequest = DataPortWaitRead() ? 1 : 0;
      return;
   }
   if (Address == LightPen_RegAimX) DataPortWriteWaitLog(LightPen_AimX);
   else if (Address == LightPen_RegAimY) DataPortWriteWaitLog((uint8_t)LightPen_AimLine(LightPen_Aim));
   else if (Address == LightPen_RegStatus) DataPortWriteWaitLog(LightPen_Status | (LightPen_Down ? LightPen_StatPenDown : 0) |
                                                                  (LightPen_Dither ? LightPen_StatDither : 0) |
                                                                  (LightPen_ButtonOurs ? LightPen_StatButton : 0));
   else if (Address == LightPen_RegStrikes) DataPortWriteWaitLog(LightPen_Strikes);
   else if (Address >= LightPen_RegID && Address < LightPen_RegID + sizeof(LightPen_ID) - 1)
      DataPortWriteWaitLog(LightPen_ID[Address - LightPen_RegID]);
   else if (Address == 7) DataPortWriteWaitLog(LightPen_Diag.Jobs);
   else if (Address == 8) DataPortWriteWaitLog(LightPen_Diag.HiByte);
   else if (Address == 9) DataPortWriteWaitLog(LightPen_Diag.DDRB);
   else if (Address == 10) DataPortWriteWaitLog(LightPen_Diag.SyncLow);
   else if (Address == 11) DataPortWriteWaitLog(DMA_State);
   else if (Address == 12) DataPortWriteWaitLog(LightPen_Diag.NoSync);
   else if (Address == 13) DataPortWriteWaitLog(LightPen_Diag.Skipped);
   else if (Address == 14) DataPortWriteWaitLog(LightPen_Diag.Starts);
   else if (Address == 15) DataPortWriteWaitLog(LightPen_Diag.Stuck);
   else if (Address == 16) DataPortWriteWaitLog((uint8_t)LightPen_LeadFor(LightPen_Leads, LightPen_AimLine(LightPen_Aim)).Lines);
   else if (Address == LightPen_RegFlags) DataPortWriteWaitLog(LightPen_Flags | (LightPen_Dither ? LightPen_FlagDither : 0) |
                                                                 (LightPen_MouseSeen ? LightPen_FlagMouseIn : 0) |
                                                                 (LightPen_PanelSeen ? LightPen_FlagPanelIn : 0));
   else if (Address == LightPen_RegPointer) DataPortWriteWaitLog(LightPen_Ptr.Sprite);
   else if (Address >= LightPen_RegCalRaw && Address < LightPen_RegCalRaw + 8)
      DataPortWriteWaitLog(LightPen_CalBytes[Address - LightPen_RegCalRaw]);
   else if (Address == LightPen_RegCal) DataPortWriteWaitLog(LightPen_CalStep | (LightPen_CalSet ? LightPen_CalDone : 0) |
                                                               ((LightPen_Flags & LightPen_FlagNoTouch) ? 0 : LightPen_CalTouch) |
                                                               (LightPen_PanelSeen ? LightPen_CalPanel : 0));
}
