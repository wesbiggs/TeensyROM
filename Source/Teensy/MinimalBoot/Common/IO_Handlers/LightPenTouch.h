// SPDX-License-Identifier: MIT

// A USB touch screen for the light pen (IOH_LightPen.c, "USB Touchscreen Light Pen"): the HID
//  digitizer collections a touch panel reports, Touch Screen, Pen or Digitizer (page $0D), with
//  the first contact's tip switch and absolute X and Y.  USBHost_t36's own DigitizerController
//  only takes a vendor collection, so this reads the standard ones.
//
// A multi-touch panel lists one block of fields per finger in each report; only the first block
//  is kept, so one finger steers the pen.  Untested on a panel: written to the HID usage tables.
//
// Runs in the USB host's interrupt; PollLightPen reads it with that interrupt masked.

#define LightPenTouch_UsageTip     0x000D0042  // Tip Switch: the finger or pen is on the glass
#define LightPenTouch_UsageCount   0x000D0054  // Contact Count: fingers down, in a frame's first report
#define LightPenTouch_UsageX       0x00010030
#define LightPenTouch_UsageY       0x00010031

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
      if (topusage != 0x000D0001 && topusage != 0x000D0002 && topusage != 0x000D0004) return CLAIM_NO;
      if (mydevice != NULL && dev != mydevice) return CLAIM_NO;
      mydevice = dev;
      Claimed++;
      return CLAIM_REPORT;
   }
   void disconnect_collection(Device_t *) override
   {
      if (Claimed && --Claimed == 0) { mydevice = NULL; Down = false; Event = true; }
   }
   void hid_input_begin(uint32_t, uint32_t, int lgmin, int lgmax) override
   {
      ItemMin = lgmin;
      ItemMax = lgmax;
      InReport = true;
   }
   void hid_input_data(uint32_t usage, int32_t value) override
   {
      if (usage == LightPenTouch_UsageTip) { if (!GotTip) { GotTip = true; NewDown = value != 0; } }
      else if (usage == LightPenTouch_UsageCount) { GotCount = true; Count = value; }
      else if (usage == LightPenTouch_UsageX) { if (!GotX) { GotX = true; NewX = value; NewMinX = ItemMin; NewMaxX = ItemMax; } }
      else if (usage == LightPenTouch_UsageY) { if (!GotY) { GotY = true; NewY = value; NewMinY = ItemMin; NewMaxY = ItemMax; } }
   }
   void hid_input_end() override
   {
      if (!InReport) return;
      InReport = false;
      // a multi-touch panel in hybrid mode sends a frame's fingers over several reports, and gives
      //  the contact count only in the first: a count of 0 marks a later one, with other fingers
      if (GotTip && !(GotCount && Count == 0))
      {
         Down = NewDown;
         if (GotX && GotY)
         {
            X = NewX;
            Y = NewY;
            MinX = NewMinX; MaxX = NewMaxX;
            MinY = NewMinY; MaxY = NewMaxY;
         }
         Event = true;
      }
      GotTip = GotCount = GotX = GotY = false;
   }

private:
   volatile bool Event = false;
   uint8_t Claimed = 0;
   bool InReport = false, GotTip = false, GotCount = false, GotX = false, GotY = false, NewDown = false;
   int32_t Count = 0, ItemMin = 0, ItemMax = 0;
   int32_t NewX = 0, NewY = 0, NewMinX = 0, NewMaxX = 0, NewMinY = 0, NewMaxY = 0;
};
