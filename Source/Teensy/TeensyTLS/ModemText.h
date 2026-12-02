// SPDX-License-Identifier: MIT
//
// The modem's conversions and checks that need nothing from the board, in a
// header of their own so Source/Teensy/tests/teensytls-modem.test.js can hold
// them to what they stand for.
#pragma once
#include <stdint.h>
#include <string.h>
#include <strings.h>

// IOH_TeensyROM.c's ASCIItoPETSCII, entry for entry, as code: that file is the
// main image's TR menu handler, which no host links.
FLASHMEM static uint8_t HostToPETSCII(uint8_t c)
{
   c &= 0x7f;
   if (c < 32) return c == 9 ? 32 : (c == 10 || c == 13) ? c : 0;
   if (c >= 'A' && c <= 'Z') return c + 32;
   if (c >= 'a' && c <= 'z') return c - 32;
   switch (c)
   {
      case '\\': return 47;
      case '_':  return 164;
      case '`':  return 39;
      case '{':  return 179;
      case '|':  return 125;
      case '}':  return 171;
      case '~':  return 178;
      case 127:  return 95;
   }
   return c;
}

// A key the C64 sent, as ASCII with its case kept: unshifted letters are the
// lower case the C64's text screen shows them in. Everything but a letter or
// the left-arrow key comes out as the SwiftLink's own SwiftTxBufToLcaseASSCII
// makes it, so a dial string reads as the AT parser read it.
FLASHMEM static char CaseKept(uint8_t key)
{
   if (key >= 0x41 && key <= 0x5a) return key + 0x20;
   if (key >= 0xc1 && key <= 0xda) return key - 0x80;
   if (key == 0x5f) return '_';   // the left-arrow key
   key &= 0x7f;
   if (key & 0x40) key |= 0x20;
   return key;
}

// Whether the SwiftLink stores `key` at `offset` in TxMsg, rather than taking
// it as a backspace: IOH_Swiftlink.c's test, on the key it has lower-cased.
inline bool TypedKeyStored(uint32_t offset, uint8_t key)
{
   key &= 0x7f;
   if (key & 0x40) key |= 0x20;
   return !(offset && (key == 0x08 || key == 0x14));
}

// What DMA may write: from the screen up to the I/O area, which DMA would
// write instead of RAM. Below $0400 are the zero page, the stack and the
// KERNAL's and BASIC's pages, which a running BASIC is using.
static constexpr uint16_t PrgFloor = 0x0400, PrgCeiling = 0xD000;

// A .tls file's size, before it is read: empty is BASIC alone, and a program
// is a load address and at least one byte, no more than fits.
inline bool PrgSizeFits(uint32_t size) { return size == 0 || (size >= 3 && size <= PrgCeiling - PrgFloor + 2); }

// Its load address and length once read.
inline bool PrgPlaceFits(uint16_t load, uint32_t len) { return load >= PrgFloor && load + len <= PrgCeiling; }

// A Content-Type header's value, what follows its colon, that a +tr fetch
// sends on as a page: text/* and XHTML. Anything else is saved to the card.
inline bool TextContent(const char *value)
{
   while (*value == ' ' || *value == '\t') value++;
   return strncasecmp(value, "text/", 5) == 0 || strncasecmp(value, "application/xhtml+xml", 21) == 0;
}

// `text` into `out` (`size` bytes, at least 1) as HTML text, "&" and "<" as
// entities, so a saved file's name reaches the browser as it is spelled. Cut
// before an entity that would not fit whole; returns the length written.
inline size_t HtmlText(char *out, size_t size, const char *text)
{
   size_t len = 0;
   for (; *text; text++)
   {
      const char *as = *text == '&' ? "&amp;" : *text == '<' ? "&lt;" : nullptr;
      const size_t n = as ? strlen(as) : 1;
      if (len + n >= size) break;
      if (as) memcpy(out + len, as, n); else out[len] = *text;
      len += n;
   }
   out[len] = 0;
   return len;
}

// `name` with `n` before its extension, into `out` (`size` bytes, apart from
// `name`): "a.zip" as "a1.zip", its stem cut to fit. False if not one letter
// of the stem would.
inline bool NumberedName(char *out, size_t size, const char *name, unsigned n)
{
   const char *dot = strrchr(name, '.');
   if (!dot || dot == name) dot = name + strlen(name);
   char digits[10];
   size_t nd = 0;
   do digits[sizeof(digits) - ++nd] = '0' + n % 10; while (n /= 10);
   const size_t ext = strlen(dot);
   size_t stem = dot - name;
   if (nd + ext + 1 >= size) return false;
   if (stem + nd + ext >= size) stem = size - 1 - nd - ext;
   memcpy(out, name, stem);
   memcpy(out + stem, digits + sizeof(digits) - nd, nd);
   memcpy(out + stem + nd, dot, ext + 1);
   return true;
}
