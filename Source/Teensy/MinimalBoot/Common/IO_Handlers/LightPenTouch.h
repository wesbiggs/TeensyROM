// SPDX-License-Identifier: MIT

// A USB touch screen for the light pen (IOH_LightPen.c, "USB Light Pen"): the HID
//  digitizer collections a touch panel reports, Touch Screen, Pen or Digitizer (page $0D), with
//  the first contact's tip switch and absolute X and Y.  USBHost_t36's own DigitizerController
//  only takes a vendor collection, so this reads the standard ones.
//
// A multi-touch panel lists one block of fields per finger in each report; only the first block
//  is kept, so one finger steers the pen.
//
// Many panels also offer an absolute mouse on another interface, and a panel that has not been
//  switched to multi-touch (Device Mode, which Windows sets) reports there instead.  So the mouse
//  collection of a device whose touch screen is already claimed is claimed too, read the same
//  way, with button 1 as the tip switch.  This driver is registered before USBHost_t36's
//  MouseController so that it is asked first; a mouse on any other device is left to that one.
//
// Written to the descriptor of a HAMTYSAN 10.1" panel (USB 27C0:0859, "TouchScreen"): report $0D,
//  ten fingers of tip switch, contact ID, X 0-16383 and Y 0-9599, then scan time and contact count;
//  report 7, an absolute mouse with the same ranges.  The panel's touch USB-C port is the one
//  its power adapter is drawn on; the other carries only a WCH device with no touch input.
//
// Runs in the USB host's interrupt; PollLightPen reads it with that interrupt masked.
//  It also tells gestures apart (TouchGesture.h) whatever handler runs: a swipe up from the bottom
//  border, which takes the TR back to its menu, and taps and sideways swipes for the menu.

#include "TouchGesture.h"

#define LightPenTouch_UsageTip     0x000D0042  // Tip Switch: the finger or pen is on the glass
#define LightPenTouch_UsageCount   0x000D0054  // Contact Count: fingers down, in a frame's first report
#define LightPenTouch_UsageX       0x00010030
#define LightPenTouch_UsageY       0x00010031
#define LightPenTouch_UsageButton1 0x00090001  // the absolute mouse's tip

class LightPenTouchInput : public USBHIDInput
{
public:
   LightPenTouchInput(USBHost &) { USBHIDParser::driver_ready_for_hid_collection(this); }
   bool Available() const { return Event; }
   void Clear() { Event = false; }
   bool Down = false;
   int32_t X = 0, Y = 0;
   int32_t MinX = 0, MaxX = 0, MinY = 0, MaxY = 0;  // the panel's logical ranges, from its descriptor

protected:
   hidclaim_t claim_collection(USBHIDParser *, Device_t *dev, uint32_t topusage) override
   {  // Digitizer page: 1 Digitizer, 2 Pen, 4 Touch Screen
      const bool Touch = topusage == 0x000D0001 || topusage == 0x000D0002 || topusage == 0x000D0004;
      const bool PanelMouse = (topusage == 0x00010002 || topusage == 0x00010001) && mydevice != NULL && dev == mydevice;
      if (!Touch && !PanelMouse) return CLAIM_NO;
      if (mydevice != NULL && dev != mydevice) return CLAIM_NO;
      mydevice = dev;
      Claimed++;
      return CLAIM_REPORT;
   }
   void disconnect_collection(Device_t *) override
   {
      if (Claimed && --Claimed == 0) { mydevice = NULL; Down = false; Event = true; TouchGesture_Cancel(Gesture); }
   }
   void hid_input_begin(uint32_t, uint32_t, int lgmin, int lgmax) override
   {
      ItemMin = lgmin;
      ItemMax = lgmax;
      InReport = true;
   }
   void hid_input_data(uint32_t usage, int32_t value) override
   {
      if (usage == LightPenTouch_UsageTip || usage == LightPenTouch_UsageButton1)
      {
         if (!GotTip) { GotTip = true; NewDown = value != 0; }
      }
      else if (usage == LightPenTouch_UsageCount) { GotCount = true; Count = value; }
      else if (usage == LightPenTouch_UsageX) { if (!GotX) { GotX = true; NewX = value; NewMinX = ItemMin; NewMaxX = ItemMax; } }
      else if (usage == LightPenTouch_UsageY) { if (!GotY) { GotY = true; NewY = value; NewMinY = ItemMin; NewMaxY = ItemMax; } }
   }
   void hid_input_end() override
   {
      if (!InReport) return;
      InReport = false;
      // a multi-touch panel in hybrid mode sends a frame's fingers over several reports, and gives
      //  the contact count only in the first: a count of 0 with a finger down marks a later one,
      //  with other fingers.  A count of 0 with the first finger up is the last finger lifting.
      if (GotTip && !(GotCount && Count == 0 && NewDown))
      {
         Down = NewDown;
         if (GotX && GotY)
         {
            X = NewX;
            Y = NewY;
            MinX = NewMinX; MaxX = NewMaxX;
            MinY = NewMinY; MaxY = NewMaxY;
         }
         Deliver();
      }
      GotTip = GotCount = GotX = GotY = false;
   }

   void Deliver()
   {
      Event = true;
      const uint8_t G = TouchGesture_Report(Gesture, Down, X, Y, millis(), MinX, MaxX, MinY, MaxY);
      if (G == TouchGesture_UpFromBottom) SwipeUp = true;
      else if (G != TouchGesture_None)
      {
         MenuGestureX = Gesture.X0;
         MenuGestureY = Gesture.Y0;
         MenuGesture = G;
      }
   }

public:
   // A touch from the host (MouseInputCommand), as a report from a panel whose range is 0-65535 each way:
   //  through the same calibration and gestures as the panel's own.  Main loop, with IRQ_USBHS masked.
   void HostReport(bool HostTip, uint16_t HostX, uint16_t HostY)
   {
      HostDown = HostTip;
      Down = HostTip;
      X = HostX;
      Y = HostY;
      MinX = MinY = 0;
      MaxX = MaxY = 0xffff;
      Deliver();
   }
   // a panel plugged in, or the host's finger down: what may hold the pen to the screen
   bool Present() { return static_cast<USBHIDInput &>(*this) || HostDown; }

public:
   // Gestures (TouchGesture.h), each kept until taken: a swipe up from the bottom border, and the last
   //  tap or sideways swipe, with where it landed, for the TR menu
   bool TakeSwipeUp() { const bool S = SwipeUp; SwipeUp = false; return S; }
   uint8_t TakeMenuGesture(int32_t &GX, int32_t &GY)
   {
      const uint8_t G = MenuGesture;
      GX = MenuGestureX;
      GY = MenuGestureY;
      MenuGesture = TouchGesture_None;
      return G;
   }

private:
   volatile bool Event = false;
   volatile bool SwipeUp = false;
   bool HostDown = false;
   volatile uint8_t MenuGesture = TouchGesture_None;
   volatile int32_t MenuGestureX = 0, MenuGestureY = 0;
   TouchGestureState Gesture;
   uint8_t Claimed = 0;
   bool InReport = false, GotTip = false, GotCount = false, GotX = false, GotY = false, NewDown = false;
   int32_t Count = 0, ItemMin = 0, ItemMax = 0;
   int32_t NewX = 0, NewY = 0, NewMinX = 0, NewMaxX = 0, NewMinY = 0, NewMaxY = 0;
};
