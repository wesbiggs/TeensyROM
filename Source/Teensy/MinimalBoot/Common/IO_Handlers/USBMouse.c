// SPDX-License-Identifier: MIT

// A USB mouse on the TR's USB host port, read through registers at $DF00 beside GeoRAM, in the
//  part of IO2 that GeoRAM leaves free, and at $DE00 beside the REU (IOH_REU_TRPage) or alone (IOH_USBMouse).
//  It cannot be a 1351: the SID's POT lines are not on the cartridge port, so only software
//  with a TR driver sees it (tools/geos).
//
//    +0     X movement since the last read of +0, signed, right is positive
//    +1     Y movement since the last read of +1, signed, down is positive
//    +2     buttons, 1 = pressed: bit 0 left, bit 1 right, bit 2 middle; bit 7 (TR+) a finger is on a
//            USB touch screen, at +6 and +7
//    +3..5  "TRM", for a driver to tell that the registers are there
//    +6     (TR+) the finger's X on the text window, in 2-pixel steps: 0-159
//    +7     (TR+) its Y, in lines: 0-199
//  The touch position goes through the light pen's touch calibration, if one is saved.

#define USBMouse_RegButtons  2
#define USBMouse_RegID       3
#define USBMouse_RegTouchX   6
#define USBMouse_RegTouchY   7
#define USBMouse_TouchDown   0x80  // in +2; the mouse's own buttons are bits 0-6
#define USBMouse_StepShift   2     // USB mice count ~1000 per inch; GEOS's screen is 320 wide
#define USBMouse_MaxStep     127
#define USBMouse_ReadyByte   0xff
#define USBMouse_ReadyNext   0x100

// +3 on: the ID, then on the TR+ the touch position, which the main loop writes
#ifdef Fab04_FullDMACapable
static volatile uint8_t USBMouse_Regs[] = { 'T', 'R', 'M', 0, 0 };
#else
static volatile uint8_t USBMouse_Regs[] = { 'T', 'R', 'M' };
#endif
static volatile int32_t USBMouse_Counts[2];   // USB counts, written only by the main loop
static volatile int32_t USBMouse_StepsRead[2];  // written only by the IO ISR, after InitUSBMouse
static volatile uint8_t USBMouse_Buttons;     // the mouse's and the touch screen's
static uint8_t USBMouse_MouseButtons;
// The next read's byte, kept ready so a read drives the bus before any arithmetic. The bits
//  above it count reads, so the main loop can tell that a read slipped in while it computed.
static volatile uint32_t USBMouse_Ready[2];

static int32_t USBMouse_Steps(uint8_t Axis)
{
   return USBMouse_Counts[Axis] >> USBMouse_StepShift;  // floors, so no wider dead zone at 0
}

static uint8_t USBMouse_NextStep(uint8_t Axis)
{
   int32_t Step = USBMouse_Steps(Axis) - USBMouse_StepsRead[Axis];
   if (Step > USBMouse_MaxStep) Step = USBMouse_MaxStep;
   else if (Step < -USBMouse_MaxStep) Step = -USBMouse_MaxStep;
   return (uint8_t)Step;
}

static void USBMouse_UpdateReady()
{
   for (uint8_t Axis = 0; Axis < 2; Axis++)
   {
      uint32_t Ready = __atomic_load_n(&USBMouse_Ready[Axis], __ATOMIC_RELAXED);
      uint32_t Next;
      do Next = (Ready & ~USBMouse_ReadyByte) | USBMouse_NextStep(Axis);
      while (!__atomic_compare_exchange_n(&USBMouse_Ready[Axis], &Ready, Next, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
   }
}

#ifdef Fab04_FullDMACapable
#include "LightPenMath.h"
static uint8_t USBMouse_TouchCal[4];  // the light pen's saved touch calibration
static bool    USBMouse_FingerDown;

// A touch screen's report, if one came: where the finger is, for +6 and +7
FLASHMEM static void USBMouse_PollTouch()
{
   if (!usbHostTouch.Available()) return;
   NVIC_DISABLE_IRQ(IRQ_USBHS);
   asm volatile("dsb\n\tisb" ::: "memory");
   const bool Down = usbHostTouch.Down;
   const int32_t RX = usbHostTouch.X, RY = usbHostTouch.Y;
   const int32_t MinX = usbHostTouch.MinX, MaxX = usbHostTouch.MaxX;
   const int32_t MinY = usbHostTouch.MinY, MaxY = usbHostTouch.MaxY;
   usbHostTouch.Clear();
   asm volatile("" ::: "memory");
   NVIC_ENABLE_IRQ(IRQ_USBHS);
   if (MaxX <= MinX || MaxY <= MinY)
   {  // no range yet: nothing to place the finger by
      USBMouse_FingerDown = false;
      return;
   }
   const LightPenGeom G = (TimingVidTODClks & rvtcNTSC) ? LightPen_NTSC : LightPen_PAL;
   LightPenTouchCal C;
   if (!LightPen_TouchCalFromBytes(G, USBMouse_TouchCal, MinX, MaxX, MinY, MaxY, C))
      C = LightPen_TouchDefault(G, MinX, MaxX, MinY, MaxY);
   uint8_t X2, Y;
   LightPen_TouchScreen(C, RX, RY, X2, Y);
   // position first, so a driver that sees the finger down reads where it is
   USBMouse_Regs[USBMouse_RegTouchX - USBMouse_RegID] = X2;
   USBMouse_Regs[USBMouse_RegTouchY - USBMouse_RegID] = Y;
   USBMouse_FingerDown = Down;
}
#endif

FLASHMEM void PollUSBMouse()
{
#ifdef Fab04_FullDMACapable
   USBMouse_PollTouch();
   const uint8_t Touch = USBMouse_FingerDown ? USBMouse_TouchDown : 0;
#else
   const uint8_t Touch = 0;
#endif
   // MouseController is also a BTHIDInput, so its own bool conversion is ambiguous
   if (!static_cast<USBHIDInput &>(usbHostMouse))
   {
      // unplugging leaves the library's last report in place, for a replug to deliver
      usbHostMouse.mouseDataClear();
      USBMouse_MouseButtons = 0;
      USBMouse_Buttons = Touch;
      return;
   }
   if (!usbHostMouse.available())
   {
      USBMouse_Buttons = USBMouse_MouseButtons | Touch;
      return;
   }
   // the USB ISR writes each report straight into the controller, and mouseDataClear()
   //  would drop one that lands between these reads and the clear
   NVIC_DISABLE_IRQ(IRQ_USBHS);
   // the Cortex-M7 can still take the IRQ after the NVIC write until a DSB and ISB
   asm volatile("dsb\n\tisb" ::: "memory");
   int32_t X = usbHostMouse.getMouseX();
   int32_t Y = usbHostMouse.getMouseY();
   uint8_t Buttons = usbHostMouse.getButtons() & ~USBMouse_TouchDown;
   usbHostMouse.mouseDataClear();
   asm volatile("" ::: "memory");
   NVIC_ENABLE_IRQ(IRQ_USBHS);
   USBMouse_Counts[0] += X;
   USBMouse_Counts[1] += Y;
   USBMouse_MouseButtons = Buttons;
   USBMouse_Buttons = Buttons | Touch;
   USBMouse_UpdateReady();
}

// Movement from before the handler started (at the TR menu) is not the C64's to see
FLASHMEM void InitUSBMouse()
{
   usbHostMouse.mouseDataClear();
   USBMouse_MouseButtons = 0;
#ifdef Fab04_FullDMACapable
   usbHostTouch.Clear();
   USBMouse_FingerDown = false;
   EEPROM.get(eepAdTouchCal, USBMouse_TouchCal);
#endif
   for (uint8_t Axis = 0; Axis < 2; Axis++)
   {
      USBMouse_StepsRead[Axis] = USBMouse_Steps(Axis);
      USBMouse_Ready[Axis] = 0;
   }
}

void USBMouseIORead(uint8_t Address)
{
   if (Address < 2)
   {
      uint32_t Ready = USBMouse_Ready[Address];
      DataPortWriteWaitLog((uint8_t)Ready);
      USBMouse_StepsRead[Address] += (int8_t)Ready;
      USBMouse_Ready[Address] = (Ready & ~USBMouse_ReadyByte) + USBMouse_ReadyNext + USBMouse_NextStep(Address);
   }
   else if (Address == USBMouse_RegButtons) DataPortWriteWaitLog(USBMouse_Buttons);
   else if (Address < USBMouse_RegID + sizeof(USBMouse_Regs))
      DataPortWriteWaitLog(USBMouse_Regs[Address - USBMouse_RegID]);
}
