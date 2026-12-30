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
//            tells a driver that +6 and +7 answer (older firmware leaves them open, and bit 7 is button 8)
//    +3..5  "TRM", for a driver to tell that the registers are there
//    +6     wheel notches since the last read of +6, signed, away from the user is positive
//    +7     feature bits, all 0: each is kept for a later addition that a driver needs to detect
//  X and Y count steps of the Settings menu's USB mouse divider; the wheel counts notches.
//
// A host can add to them over the remote protocol (MouseInputCommand, docs/ControlComms.md): a virtual
//  mouse, in the USB mouse's counts, or a touch surface, whose absolute points move the pointer as a
//  trackpad does while a contact is held.  Its buttons are ORed with the USB mouse's.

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
#define USBMouse_MaxStep     127
#define USBMouse_ReadyByte   0xff
#define USBMouse_ReadyNext   0x100

static const char USBMouse_ID[] = "TRM";
static uint8_t USBMouse_Divider = rpud3MouseDividerDefault;  // set by InitUSBMouse
static int32_t USBMouse_Counts[USBMouse_Axes];   // USB counts, main loop only
static volatile int32_t USBMouse_Steps[USBMouse_Axes];  // Counts over the divider, written only by the main loop
static volatile int32_t USBMouse_StepsRead[USBMouse_Axes];  // written only by the IO ISR, after InitUSBMouse
static volatile uint8_t USBMouse_Buttons = USBMouse_NewRegsFlag;
static uint8_t USBMouse_USBButtons, USBMouse_HostButtons;   // main loop only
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

FLASHMEM void PollUSBMouse()
{
   // MouseController is also a BTHIDInput, so its own bool conversion is ambiguous
   if (!static_cast<USBHIDInput &>(usbHostMouse))
   {
      // unplugging leaves the library's last report in place, for a replug to deliver
      usbHostMouse.mouseDataClear();
      USBMouse_USBButtons = 0;
      USBMouse_Buttons = USBMouse_HostButtons | USBMouse_NewRegsFlag;
      return;
   }
   if (!usbHostMouse.available()) return;
   // the USB ISR writes each report straight into the controller, and mouseDataClear()
   //  would drop one that lands between these reads and the clear
   NVIC_DISABLE_IRQ(IRQ_USBHS);
   // the Cortex-M7 can still take the IRQ after the NVIC write until a DSB and ISB
   asm volatile("dsb\n\tisb" ::: "memory");
   int32_t X = usbHostMouse.getMouseX();
   int32_t Y = usbHostMouse.getMouseY();
   int32_t Wheel = usbHostMouse.getWheel();
   uint8_t Buttons = usbHostMouse.getButtons();
   usbHostMouse.mouseDataClear();
   asm volatile("" ::: "memory");
   NVIC_ENABLE_IRQ(IRQ_USBHS);
   USBMouse_Counts[0] += X;
   USBMouse_Counts[1] += Y;
   USBMouse_Counts[USBMouse_Wheel] += Wheel;
   USBMouse_USBButtons = Buttons;
   USBMouse_Buttons = Buttons | USBMouse_HostButtons | USBMouse_NewRegsFlag;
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

// Relative: X and Y in the USB mouse's counts, signed.  Absolute: X and Y unsigned, a point on the surface.
FLASHMEM void USBMouse_HostInput(uint8_t Flags, uint8_t Buttons, uint16_t X, uint16_t Y, int8_t Wheel)
{
   if (Flags & USBMouse_HostAbsolute)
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
   else
   {
      USBMouse_Counts[0] += (int16_t)X;
      USBMouse_Counts[1] += (int16_t)Y;
   }
   USBMouse_Counts[USBMouse_Wheel] += Wheel;
   USBMouse_HostButtons = Buttons;
   USBMouse_Buttons = USBMouse_USBButtons | Buttons | USBMouse_NewRegsFlag;
   USBMouse_UpdateSteps();
   USBMouse_UpdateReady();
}

// Movement and buttons from before the handler started (at the TR menu) are not the C64's to see
FLASHMEM void InitUSBMouse()
{
   usbHostMouse.mouseDataClear();
   USBMouse_USBButtons = USBMouse_HostButtons = 0;
   USBMouse_HostTracking = false;
   USBMouse_Buttons = USBMouse_NewRegsFlag;
   USBMouse_Divider = SettingGet(stgMouseDivider);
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
   else if (Address == USBMouse_RegFeatures) DataPortWriteWaitLog(0);
}

// An IO2 read the handler has no use for: false unless it is the mouse's, at $DF30
__attribute__((always_inline)) static inline bool USBMouse_IO2Read(uint8_t Address)
{
   uint8_t Offset = Address - USBMouse_IO2Base;
   if (Offset >= USBMouse_NumRegs) return false;
   USBMouseIORead(Offset);
   return true;
}
