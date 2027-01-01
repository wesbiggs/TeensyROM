// SPDX-License-Identifier: MIT

// A USB mouse on the TR's USB host port, read through registers at $DF30 under every handler that carries
//  it, and where drivers written before that look: at $DF00 beside GeoRAM, in the part of IO2 that GeoRAM
//  leaves free, and at $DE00 beside the REU (IOH_REU_TRPage) or alone (IOH_USBMouse).
//  It cannot be a 1351: the SID's POT lines are not on the cartridge port, so only software
//  with a TR driver sees it (tools/geos).
//
//    +0     X movement since the last read of +0, signed, right is positive
//    +1     Y movement since the last read of +1, signed, down is positive
//    +2     buttons, 1 = pressed: bit 0 left, bit 1 right, bit 2 middle; bit 7 always 1, which
//            tells a driver that +6 and +7 answer (older firmware leaves them open, and bit 7 is button 8).
//            Bit 6, where +7 has USBMouse_FeatTouch: a finger is on a USB touch screen (TR+)
//    +3..5  "TRM", for a driver to tell that the registers are there
//    +6     wheel notches since the last read of +6, signed, away from the user is positive
//    +7     feature bits: each marks an addition a driver needs to detect. Bit 0 (TR+, where the mouse is in
//            IO1: USB Mouse In, REU+USB Mouse/Disk): a touch screen, the finger's place at $DE80 (X on the
//            text window in 2-pixel steps, 0-159) and $DE81 (Y in lines, 0-199)
//  X and Y count steps of the Settings menu's USB mouse divider; the wheel counts notches.
//  The touch position goes through the light pen's touch calibration, if one is saved.
//
// A host can add to them over the remote protocol (MouseInputCommand, docs/ControlComms.md): a virtual
//  mouse, in the USB mouse's counts, or a touch surface.  On the TR+ a host touch is a USB touch screen's
//  report (LightPenTouch.h), so it reaches $DE80/$DE81 as one does; where the handler has no touch
//  registers, or on the TR, its absolute points also move the pointer as a trackpad does while a contact
//  is held.  Its buttons are ORed with the USB mouse's.

#define USBMouse_RegButtons  2
#define USBMouse_RegID       3
#define USBMouse_RegWheel    6
#define USBMouse_RegFeatures 7
#define USBMouse_NumRegs     8
// clear of other registers in every handler: beside the REU it repeats its unused $DF10-$DF17,
//  and beside GeoRAM it is in the block device's gap
#define USBMouse_IO2Base     0x30
#define USBMouse_Wheel       2     // the wheel's index in the per-axis arrays
#define USBMouse_Axes        3
#define USBMouse_NewRegsFlag 0x80  // in the buttons byte
#define USBMouse_TouchDown   0x40  // in the buttons byte, with USBMouse_FeatTouch: a finger is down
#define USBMouse_FeatTouch   0x01  // in +7: the touch screen, at IO1 USBMouse_TouchBase
#define USBMouse_TouchBase   0x80  // IO1: the finger's X, then Y
#define USBMouse_MaxStep     127
#define USBMouse_ReadyByte   0xff
#define USBMouse_ReadyNext   0x100

extern volatile uint8_t* IO1;  //io1 space/regs

static const char USBMouse_ID[] = "TRM";
static uint8_t USBMouse_Divider = rpud3MouseDividerDefault;  // set by InitUSBMouse
static int32_t USBMouse_Counts[USBMouse_Axes];   // USB counts, main loop only
static volatile int32_t USBMouse_Steps[USBMouse_Axes];  // Counts over the divider, written only by the main loop
static volatile int32_t USBMouse_StepsRead[USBMouse_Axes];  // written only by the IO ISR, after InitUSBMouse
static volatile uint8_t USBMouse_Buttons = USBMouse_NewRegsFlag;   // the mouse's and the touch screen's
static uint8_t USBMouse_MouseButtons, USBMouse_HostButtons;   // main loop only
static uint8_t USBMouse_Features;   // +7: USBMouse_FeatTouch where the handler answers the touch registers (InitUSBMouseTouchIO1)
// The next read's byte, kept ready so a read drives the bus before any arithmetic. The bits
//  above it count reads, so the main loop can tell that a read slipped in while it computed.
static volatile uint32_t USBMouse_Ready[USBMouse_Axes];

// The IO read only subtracts: the divide is done here, in the main loop
FLASHMEM static void USBMouse_UpdateSteps()
{
   for (uint8_t Axis = 0; Axis < USBMouse_Axes; Axis++)
   {
      int32_t Divider = Axis == USBMouse_Wheel ? 1 : USBMouse_Divider;
      int32_t Steps = USBMouse_Counts[Axis] / Divider;
      // floored: C's / rounds toward zero, which would widen the dead zone at 0
      if (USBMouse_Counts[Axis] % Divider < 0) Steps--;
      USBMouse_Steps[Axis] = Steps;
   }
}

static uint8_t USBMouse_NextStep(uint8_t Axis)
{
   int32_t Step = USBMouse_Steps[Axis] - USBMouse_StepsRead[Axis];
   if (Step > USBMouse_MaxStep) Step = USBMouse_MaxStep;
   else if (Step < -USBMouse_MaxStep) Step = -USBMouse_MaxStep;
   return (uint8_t)Step;
}

// main loop only: with two callers the compiler may outline it, and without FLASHMEM it would land in ITCM
FLASHMEM static void USBMouse_UpdateReady()
{
   for (uint8_t Axis = 0; Axis < USBMouse_Axes; Axis++)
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
static volatile uint8_t USBMouse_TouchXY[2];   // IO1 $80, $81: written by the main loop, read by the IO ISR

// A touch screen's report, if one came: where the finger is, for $DE80 and $DE81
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
   USBMouse_TouchXY[0] = X2;
   USBMouse_TouchXY[1] = Y;
   USBMouse_FingerDown = Down;
}
#endif

FLASHMEM void PollUSBMouse()
{
#ifdef Fab04_FullDMACapable
   USBMouse_PollTouch();
   const uint8_t Touch = (USBMouse_FingerDown && (USBMouse_Features & USBMouse_FeatTouch)) ? USBMouse_TouchDown : 0;
#else
   const uint8_t Touch = 0;
#endif
   // MouseController is also a BTHIDInput, so its own bool conversion is ambiguous
   if (!static_cast<USBHIDInput &>(usbHostMouse))
   {
      // unplugging leaves the library's last report in place, for a replug to deliver
      usbHostMouse.mouseDataClear();
      USBMouse_MouseButtons = 0;
      USBMouse_Buttons = USBMouse_HostButtons | USBMouse_NewRegsFlag | Touch;
      return;
   }
   if (!usbHostMouse.available())
   {
      USBMouse_Buttons = USBMouse_MouseButtons | USBMouse_HostButtons | USBMouse_NewRegsFlag | Touch;
      return;
   }
   // the USB ISR writes each report straight into the controller, and mouseDataClear()
   //  would drop one that lands between these reads and the clear
   NVIC_DISABLE_IRQ(IRQ_USBHS);
   // the Cortex-M7 can still take the IRQ after the NVIC write until a DSB and ISB
   asm volatile("dsb\n\tisb" ::: "memory");
   int32_t X = usbHostMouse.getMouseX();
   int32_t Y = usbHostMouse.getMouseY();
   int32_t Wheel = usbHostMouse.getWheel();
   uint8_t Buttons = usbHostMouse.getButtons() & ~(USBMouse_NewRegsFlag | ((USBMouse_Features & USBMouse_FeatTouch) ? USBMouse_TouchDown : 0));
   usbHostMouse.mouseDataClear();
   asm volatile("" ::: "memory");
   NVIC_ENABLE_IRQ(IRQ_USBHS);
   USBMouse_Counts[0] += X;
   USBMouse_Counts[1] += Y;
   USBMouse_Counts[USBMouse_Wheel] += Wheel;
   USBMouse_MouseButtons = Buttons;
   USBMouse_Buttons = Buttons | USBMouse_HostButtons | USBMouse_NewRegsFlag | Touch;
   USBMouse_UpdateSteps();
   USBMouse_UpdateReady();
}

#define USBMouse_HostAbsolute 0x01
#define USBMouse_HostContact  0x02
#define USBMouse_HostAbsBits  16   // an absolute point runs 0 to 65535 across the surface
// steps a contact moved across the whole surface makes: a 40-column screen's width and height,
//  where the TR's drivers move the pointer one pixel a step
static const int32_t USBMouse_HostAbsSteps[2] = {320, 200};
static bool USBMouse_HostTracking;
static uint16_t USBMouse_HostLast[2];
static int32_t USBMouse_HostFraction[2];   // of a step, in 1/65536ths

// Relative: X and Y in the USB mouse's counts, signed.  Absolute: X and Y unsigned, a point on the surface,
//  which the caller has also given the touch screen on the TR+.
FLASHMEM void USBMouse_HostInput(uint8_t Flags, uint8_t Buttons, uint16_t X, uint16_t Y, int8_t Wheel)
{
   const uint8_t TouchBit = (USBMouse_Features & USBMouse_FeatTouch) ? USBMouse_TouchDown : 0;
   if (!(Flags & USBMouse_HostAbsolute))
   {
      USBMouse_Counts[0] += (int16_t)X;
      USBMouse_Counts[1] += (int16_t)Y;
   }
   else if (!TouchBit)   // with touch registers the point is $DE80/$DE81's, not movement
   {
      const bool Contact = Flags & USBMouse_HostContact;
      const uint16_t At[2] = {X, Y};
      for (uint8_t Axis = 0; Axis < 2; Axis++)
      {
         if (Contact && USBMouse_HostTracking)
         {
            USBMouse_HostFraction[Axis] += ((int32_t)At[Axis] - USBMouse_HostLast[Axis]) * USBMouse_HostAbsSteps[Axis];
            // floored, as USBMouse_UpdateSteps floors, so a drag back to its start leaves the pointer there
            int32_t Steps = USBMouse_HostFraction[Axis] / (1 << USBMouse_HostAbsBits);
            if (USBMouse_HostFraction[Axis] % (1 << USBMouse_HostAbsBits) < 0) Steps--;
            USBMouse_HostFraction[Axis] -= Steps * (1 << USBMouse_HostAbsBits);
            USBMouse_Counts[Axis] += Steps * USBMouse_Divider;   // whole steps: the divider is for a mouse's counts
         }
         else USBMouse_HostFraction[Axis] = 0;
         USBMouse_HostLast[Axis] = At[Axis];
      }
      USBMouse_HostTracking = Contact;
   }
   USBMouse_Counts[USBMouse_Wheel] += Wheel;
   USBMouse_HostButtons = Buttons & ~TouchBit;
   USBMouse_Buttons = USBMouse_MouseButtons | USBMouse_HostButtons | USBMouse_NewRegsFlag | (USBMouse_Buttons & TouchBit);
   USBMouse_UpdateSteps();
   USBMouse_UpdateReady();
}

// Movement and buttons from before the handler started (at the TR menu) are not the C64's to see
FLASHMEM void InitUSBMouse()
{
   usbHostMouse.mouseDataClear();
   USBMouse_MouseButtons = USBMouse_HostButtons = 0;
   USBMouse_HostTracking = false;
   USBMouse_Features = 0;
   USBMouse_Buttons = USBMouse_NewRegsFlag;
#ifdef Fab04_FullDMACapable
   usbHostTouch.Clear();
   USBMouse_FingerDown = false;
   EEPROM.get(eepAdTouchCal, USBMouse_TouchCal);
#endif
   USBMouse_Divider = IO1[rwRegPwrUpDefaults3] & rpud3MouseDividerMask;
   if (!USBMouse_Divider) USBMouse_Divider = rpud3MouseDividerDefault;
   USBMouse_UpdateSteps();
   for (uint8_t Axis = 0; Axis < USBMouse_Axes; Axis++)
   {
      USBMouse_StepsRead[Axis] = USBMouse_Steps[Axis];
      USBMouse_Ready[Axis] = 0;
   }
}

__attribute__((always_inline)) static inline void USBMouse_ReadAxis(uint8_t Axis)
{
   uint32_t Ready = USBMouse_Ready[Axis];
   DataPortWriteWaitLog((uint8_t)Ready);
   USBMouse_StepsRead[Axis] += (int8_t)Ready;
   USBMouse_Ready[Axis] = (Ready & ~USBMouse_ReadyByte) + USBMouse_ReadyNext + USBMouse_NextStep(Axis);
}

void USBMouseIORead(uint8_t Address)
{
   if (Address < 2) USBMouse_ReadAxis(Address);
   else if (Address == USBMouse_RegButtons) DataPortWriteWaitLog(USBMouse_Buttons);
   else if (Address == USBMouse_RegWheel) USBMouse_ReadAxis(USBMouse_Wheel);   // ahead of the ID, which is read only to probe
   else if (Address < USBMouse_RegID + sizeof(USBMouse_ID) - 1)
      DataPortWriteWaitLog(USBMouse_ID[Address - USBMouse_RegID]);
   else if (Address == USBMouse_RegFeatures) DataPortWriteWaitLog(USBMouse_Features);
}

// The handlers with the mouse in IO1 and the touch registers beside it: USB Mouse In and REU+USB Mouse/Disk
FLASHMEM void InitUSBMouseTouchIO1()
{
   InitUSBMouse();
#ifdef Fab04_FullDMACapable
   USBMouse_Features = USBMouse_FeatTouch;
#endif
}

// An IO1 read at the touch registers ($DE80, $DE81): true if it was one, on the TR+
__attribute__((always_inline)) static inline bool USBMouse_TouchIO1(uint8_t Address)
{
#ifdef Fab04_FullDMACapable
   uint8_t Offset = Address - USBMouse_TouchBase;
   if (Offset >= sizeof USBMouse_TouchXY) return false;
   DataPortWriteWaitLog(USBMouse_TouchXY[Offset]);
   return true;
#else
   (void)Address;
   return false;
#endif
}

// An IO2 read the handler has no use for: false unless it is the mouse's, at $DF30
__attribute__((always_inline)) static inline bool USBMouse_IO2Read(uint8_t Address)
{
   uint8_t Offset = Address - USBMouse_IO2Base;
   if (Offset >= USBMouse_NumRegs) return false;
   USBMouseIORead(Offset);
   return true;
}
