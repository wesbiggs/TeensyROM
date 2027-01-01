// SPDX-License-Identifier: MIT
// light_pen_touch_test: LightPenTouch.h's reader fed through a copy of USBHost_t36's report
// descriptor walk (hid.cpp: USBHIDParser::parse and the top-collection claim pass), with the
// descriptors a HAMTYSAN 10.1" panel (27C0:0859) gave on a Mac, and reports packed by hand to
// that layout.  Prints one line per step: "claim ..." then "after NAME: down D x X y Y range ..."
// or "after NAME: no event".
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>

// --- just enough of USBHost_t36 for LightPenTouch.h ---
typedef enum { CLAIM_NO = 0, CLAIM_REPORT, CLAIM_INTERFACE } hidclaim_t;
struct Device_t { int id; };
struct USBHost {};
class USBHIDParser;
class USBHIDInput
{
public:
   virtual ~USBHIDInput() {}
   operator bool() { return mydevice != nullptr; }
   virtual hidclaim_t claim_collection(USBHIDParser *driver, Device_t *dev, uint32_t topusage) = 0;
   virtual void hid_input_begin(uint32_t, uint32_t, int, int) {}
   virtual void hid_input_data(uint32_t, int32_t) {}
   virtual void hid_input_end() {}
   virtual void disconnect_collection(Device_t *) {}
protected:
   Device_t *mydevice = nullptr;
};
static std::vector<USBHIDInput *> Drivers;  // in registration order, as available_hid_drivers_list
class USBHIDParser
{
public:
   static void driver_ready_for_hid_collection(USBHIDInput *d) { Drivers.push_back(d); }
};

static uint32_t millis() { return 0; }
#include "../MinimalBoot/Common/IO_Handlers/LightPenTouch.h"

// a stand-in for MouseController's claim: Desktop/Mouse or Pointer, one device
class StubMouse : public USBHIDInput
{
public:
   StubMouse() { USBHIDParser::driver_ready_for_hid_collection(this); }
   hidclaim_t claim_collection(USBHIDParser *, Device_t *dev, uint32_t topusage) override
   {
      if (topusage != 0x10002 && topusage != 0x10001) return CLAIM_NO;
      if (mydevice != nullptr && dev != mydevice) return CLAIM_NO;
      mydevice = dev;
      return CLAIM_REPORT;
   }
};

static std::vector<uint8_t> Hex(const char *h)
{
   std::vector<uint8_t> v;
   for (size_t i = 0; h[i] && h[i + 1]; i += 2) { unsigned b; sscanf(h + i, "%2x", &b); v.push_back((uint8_t)b); }
   return v;
}

// One HID interface: its descriptor, which driver took each top collection, and whether it uses report IDs
struct Interface
{
   std::vector<uint8_t> Desc;
   USBHIDInput *Top[6] = {};
   bool UseReportId = false;
};

static uint32_t ItemVal(const uint8_t *&p, uint8_t tag)
{
   uint32_t v = 0;
   switch (tag & 3)
   {
      case 0: p++; break;
      case 1: v = p[1]; p += 2; break;
      case 2: v = p[1] | (p[2] << 8); p += 3; break;
      case 3: v = p[1] | (p[2] << 8) | (p[3] << 16) | ((uint32_t)p[4] << 24); p += 5; break;
   }
   return v;
}

// hid.cpp's claim pass: each top collection's usage page and usage, offered to the drivers in order
static void Claim(Interface &I, Device_t *Dev, const char *Name)
{
   const uint8_t *p = I.Desc.data(), *end = p + I.Desc.size();
   uint32_t usage_page = 0, usage = 0; int level = 0, n = 0;
   while (p < end)
   {
      const uint8_t tag = *p;
      const uint32_t val = ItemVal(p, tag);
      switch (tag & 0xFC)
      {
         case 0x84: I.UseReportId = true; break;
         case 0x04: usage_page = val; break;
         case 0x08: usage = val; break;
         case 0xA0:
            if (level == 0 && n < 6)
            {
               const uint32_t top = (usage_page << 16) | usage;
               USBHIDInput *who = nullptr;
               for (USBHIDInput *d : Drivers) if (d->claim_collection(nullptr, Dev, top) != CLAIM_NO) { who = d; break; }
               I.Top[n++] = who;
               printf("claim %s %08x %s\n", Name, (unsigned)top,
                      who == nullptr ? "none" : dynamic_cast<LightPenTouchInput *>(who) ? "touch" : "mouse");
            }
            level++; usage = 0; break;
         case 0xC0: if (level > 0) level--; usage = 0; break;
         case 0x80: case 0x90: case 0xB0: usage = 0; break;
      }
   }
}

static uint32_t BitField(const uint8_t *d, uint32_t index, uint32_t size)
{
   uint32_t v = 0;
   for (uint32_t i = 0; i < size; i++) if (d[(index + i) / 8] & (1 << ((index + i) % 8))) v |= 1u << i;
   return v;
}

static int32_t SignedVal(uint32_t num, uint8_t tag)
{
   tag &= 3;
   if (tag == 1) return (int8_t)num;
   if (tag == 2) return (int16_t)num;
   return (int32_t)num;
}

// hid.cpp's parse, for variable inputs (the only kind these descriptors have), report ID first
static void Parse(Interface &I, const uint8_t *data, uint32_t len)
{
   uint8_t rid = 0;
   if (I.UseReportId) { rid = data[0]; data++; len--; }
   const uint8_t *p = I.Desc.data(), *end = p + I.Desc.size();
   USBHIDInput *driver = nullptr;
   uint32_t topusage = 0; uint8_t topindex = 0; uint8_t level = 0;
   uint16_t usage[24] = {0}; uint8_t usage_count = 0, mm_count = 0, mm_mask = 0;
   uint8_t report_id = 0; uint16_t report_size = 0, report_count = 0, usage_page = 0;
   uint32_t last_usage = 0; int32_t lmin = 0, lmax = 0; uint32_t bit = 0;
   while (p < end)
   {
      const uint8_t tag = *p;
      const uint32_t val = ItemVal(p, tag);
      bool reset_local = false;
      switch (tag & 0xFC)
      {
         case 0x04: usage_page = val; break;
         case 0x14: lmin = SignedVal(val, tag); break;
         case 0x24: lmax = SignedVal(val, tag); break;
         case 0x74: report_size = val; break;
         case 0x94: report_count = val; break;
         case 0x84: report_id = val; break;
         case 0x08: if (usage_count < 24 && val > 0x1f) usage[usage_count++] = val; break;
         case 0x18:
            if (usage_count != 255) { usage_count = 255; mm_count = 0; mm_mask = 0; }
            usage[mm_count * 2] = val; mm_mask |= 1; if (mm_mask == 3) { mm_count++; mm_mask = 0; } break;
         case 0x28:
            if (usage_count != 255) { usage_count = 255; mm_count = 0; mm_mask = 0; }
            usage[mm_count * 2 + 1] = val; mm_mask |= 2; if (mm_mask == 3) { mm_count++; mm_mask = 0; } break;
         case 0xA0:
            if (level == 0) { topusage = ((uint32_t)usage_page << 16) | usage[0]; driver = topindex < 6 ? I.Top[topindex++] : nullptr; }
            level++; reset_local = true; break;
         case 0xC0:
            if (level > 0) { level--; if (level == 0 && driver) { driver->hid_input_end(); driver = nullptr; } }
            reset_local = true; break;
         case 0x80:
            if (I.UseReportId && report_id != rid) { reset_local = true; break; }
            if ((val & 1) || driver == nullptr) bit += report_count * report_size;
            else
            {
               driver->hid_input_begin(topusage, val, lmin, lmax);
               uint32_t uindex = 0, uindex_max = 0xffff; bool uminmax = false; uint8_t mmi = 0;
               if (usage_count > 24) { uindex = usage[0]; uindex_max = usage[1]; uminmax = true; }
               else if (report_count > 1 && usage_count <= 1)
               { uindex = usage_count == 1 ? usage[0] : (last_usage & 0xff00) + 0x100; uminmax = true; }
               for (uint32_t i = 0; i < report_count; i++)
               {
                  uint32_t u;
                  if (uminmax)
                  {
                     u = uindex;
                     if (uindex < uindex_max) uindex++;
                     else if (mmi < mm_count) { mmi++; uindex = usage[mmi * 2]; uindex_max = usage[mmi * 2 + 1]; }
                  }
                  else { u = usage[uindex++]; if (uindex >= 23) uindex = 23; }
                  last_usage = u;
                  u |= (uint32_t)usage_page << 16;
                  const uint32_t n = BitField(data, bit, report_size);
                  if (lmin >= 0) driver->hid_input_data(u, (int32_t)n);
                  else driver->hid_input_data(u, (int32_t)(n << (32 - report_size)) >> (32 - report_size));
                  bit += report_size;
               }
            }
            reset_local = true; break;
         case 0x90: case 0xB0: reset_local = true; break;
      }
      if (reset_local) { usage_count = 0; mm_count = 0; usage[0] = 0; usage[1] = 0; }
   }
}

static void Show(LightPenTouchInput &T, const char *Name)
{
   if (!T.Available()) { printf("after %s: no event\n", Name); return; }
   printf("after %s: down %d x %ld y %ld range %ld-%ld %ld-%ld\n", Name, T.Down ? 1 : 0, (long)T.X, (long)T.Y,
          (long)T.MinX, (long)T.MaxX, (long)T.MinY, (long)T.MaxY);
   T.Clear();
}

// report $0D: ten fingers of [tip | 3 pad | id<<4][X lo][X hi][Y lo][Y hi], then scan time (2) and contact count
static std::vector<uint8_t> Touch(bool Tip, int X, int Y, int Count, bool SecondFinger = false)
{
   std::vector<uint8_t> r(1 + 50 + 3, 0);
   r[0] = 0x0D;
   r[1] = Tip ? 1 : 0;
   r[2] = X & 0xFF; r[3] = X >> 8; r[4] = Y & 0xFF; r[5] = Y >> 8;
   if (SecondFinger) { r[6] = 1 | (1 << 4); r[7] = 0x10; r[8] = 0x00; r[9] = 0x10; r[10] = 0x00; }
   r[51] = 0x34; r[52] = 0x12;
   r[53] = (uint8_t)Count;
   return r;
}

// report 7: [3 buttons, 5 pad][X lo][X hi][Y lo][Y hi][wheel]
static std::vector<uint8_t> Mouse(bool Button, int X, int Y)
{
   return { 0x07, (uint8_t)(Button ? 1 : 0), (uint8_t)(X & 0xFF), (uint8_t)(X >> 8), (uint8_t)(Y & 0xFF), (uint8_t)(Y >> 8), 0 };
}

int main()
{
   USBHost Host;
   LightPenTouchInput Touchy(Host);  // registered first, as in IOHandlers.h
   StubMouse Mouser;
   Device_t Panel{1}, OtherMouse{2};

   Interface Dig, Vendor, PanelMouse, Real;
   Dig.Desc = Hex("050d0904a101850d050d0922a1020942150025017501950181029503810109517504250f95018102050126ff3f7510550e6511093035004679088102267f25468a0309318102050dc00922a1020942150025017501950181029503810109517504250f95018102050126ff3f7510550e6511093035004679088102267f25468a0309318102050dc00922a1020942150025017501950181029503810109517504250f95018102050126ff3f7510550e6511093035004679088102267f25468a0309318102050dc00922a1020942150025017501950181029503810109517504250f95018102050126ff3f7510550e6511093035004679088102267f25468a0309318102050dc00922a1020942150025017501950181029503810109517504250f95018102050126ff3f7510550e6511093035004679088102267f25468a0309318102050dc00922a1020942150025017501950181029503810109517504250f95018102050126ff3f7510550e6511093035004679088102267f25468a0309318102050dc00922a1020942150025017501950181029503810109517504250f95018102050126ff3f7510550e6511093035004679088102267f25468a0309318102050dc00922a1020942150025017501950181029503810109517504250f95018102050126ff3f7510550e6511093035004679088102267f25468a0309318102050dc00922a1020942150025017501950181029503810109517504250f95018102050126ff3f7510550e6511093035004679088102267f25468a0309318102050dc00922a1020942150025017501950181029503810109517504250f95018102050126ff3f7510550e6511093035004679088102267f25468a0309318102050dc027ffff0000751095010956810209541500257f950175088102850a09559501250fb102c0050d090ea10185210922a100095209531500250a75089502b102c0c0");
   Vendor.Desc = Hex("060aff09ffa101855009ff15002600ff7508953f8106855109ff15002600ff7508953f9106c0");
   PanelMouse.Desc = Hex("05010902a10185070901a100050919012903150025017501950381027501950581030501093075109501550e6511350046790826ff3f81020931468a03267f25810209381581257f750895018106c0c0");
   Real.Desc = Hex("05010902a1010901a100050919012903150025017501950381027505950181030501093009311581257f750895028106c0c0");

   Claim(Dig, &Panel, "digitizer");
   Claim(Vendor, &Panel, "vendor");
   Claim(PanelMouse, &Panel, "panelmouse");
   Claim(Real, &OtherMouse, "realmouse");

   std::vector<uint8_t> r;
   r = Touch(true, 8192, 4800, 1);        Parse(Dig, r.data(), r.size()); Show(Touchy, "touch");
   r = Touch(true, 100, 9000, 2, true);   Parse(Dig, r.data(), r.size()); Show(Touchy, "twofingers");
   r = Touch(true, 50, 60, 0);            Parse(Dig, r.data(), r.size()); Show(Touchy, "hybridlater");
   r = Touch(false, 100, 9000, 0);        Parse(Dig, r.data(), r.size()); Show(Touchy, "lift");
   r = Mouse(true, 16383, 0);             Parse(PanelMouse, r.data(), r.size()); Show(Touchy, "mousedown");
   r = Mouse(false, 16383, 0);            Parse(PanelMouse, r.data(), r.size()); Show(Touchy, "mouseup");

   // the host's touches (MouseInputCommand), on a reader no panel has claimed
   LightPenTouchInput Hosted(Host);
   printf("host present %d\n", Hosted.Present() ? 1 : 0);
   Hosted.HostReport(true, 32768, 49152);  Show(Hosted, "hostdown");
   printf("host present %d\n", Hosted.Present() ? 1 : 0);
   Hosted.HostReport(false, 32768, 49152); Show(Hosted, "hostup");
   printf("host present %d\n", Hosted.Present() ? 1 : 0);
   // a swipe up from the bottom border, as a panel's: back to the TR menu
   Hosted.HostReport(true, 32768, 65535);
   Hosted.HostReport(true, 32768, 40000);
   Hosted.HostReport(true, 32768, 16000);
   Hosted.HostReport(false, 32768, 16000);
   printf("host swipe up %d\n", Hosted.TakeSwipeUp() ? 1 : 0);
   return 0;
}
