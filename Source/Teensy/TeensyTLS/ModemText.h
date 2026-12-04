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
FLASHMEM static size_t HtmlText(char *out, size_t size, const char *text)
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

// ---- file:// and the rewrite pseudo-CGI ------------------------------------------

inline int HexDigit(char c)
{
   if (c >= '0' && c <= '9') return c - '0';
   c |= 0x20;
   return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// %XX escapes decoded in place, and with `plus` a "+" as a space, as a form
// sends a value. False for a bad escape, or one that decodes to NUL or to a
// control character, which no path or URL here may hold.
FLASHMEM static bool PercentDecode(char *s, bool plus)
{
   char *o = s;
   for (; *s; s++)
   {
      char c = *s;
      if (c == '%')
      {
         const int hi = HexDigit(s[1]), lo = hi < 0 ? -1 : HexDigit(s[2]);
         if (lo < 0) return false;
         c = (char)(hi << 4 | lo);
         if ((uint8_t)c < ' ' || c == 0x7F) return false;
         s += 2;
      }
      else if (plus && c == '+') c = ' ';
      *o++ = c;
   }
   *o = 0;
   return true;
}

// `n` bytes of `in` onto `out` (`size` bytes, `len` of it used), each byte that
// is not a letter, a digit, one of `keep` or one of "-._~" as %XX. False, with
// out as it was, if it would not fit with its NUL.
FLASHMEM static bool UrlEncode(char *out, size_t size, size_t &len, const char *in, size_t n, const char *keep)
{
   static const char hex[] PROGMEM = "0123456789ABCDEF";
   size_t at = len;
   for (size_t i = 0; i < n; i++)
   {
      const uint8_t c = in[i];
      const bool plain = (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || (c && strchr(PSTR("-._~"), c)) ||
                         (c && strchr(keep, c));
      if (at + (plain ? 1 : 3) >= size) { out[len] = 0; return false; }
      if (plain) out[at++] = c;
      else { out[at++] = '%'; out[at++] = hex[c >> 4]; out[at++] = hex[c & 15]; }
   }
   out[at] = 0;
   len = at;
   return true;
}

// The value of `name` in a query (what follows a URL's "?"), decoded as a
// form sends it, into `out` (`size` bytes). False if the query has none, or it
// does not decode or fit.
FLASHMEM static bool QueryValue(const char *query, const char *name, char *out, size_t size)
{
   const size_t nameLen = strlen(name);
   for (const char *p = query; *p; p += strcspn(p, "&"), p += *p == '&')
   {
      if (strncmp(p, name, nameLen) != 0 || p[nameLen] != '=') continue;
      const char *v = p + nameLen + 1;
      const size_t len = strcspn(v, "&#");
      if (len >= size) return false;
      memcpy(out, v, len);
      out[len] = 0;
      return PercentDecode(out, true);
   }
   return false;
}

// The rewrite pseudo-CGI, file:///rewrite?t=<template>&q=<query>: the URL
// that is template t with each "%s" in it replaced by q, URL-encoded (a "/"
// kept, so "owner/repo" stays a path). Into `out` (`size` bytes); false if t
// is missing, is no http://, https:// or file:// URL, or the result would not
// fit. A missing q is empty.
FLASHMEM static bool Rewrite(char *out, size_t size, const char *query)
{
   char t[256], q[256];
   if (!QueryValue(query, "t", t, sizeof(t))) return false;
   if (!QueryValue(query, "q", q, sizeof(q))) q[0] = 0;
   if (strncasecmp(t, PSTR("https://"), 8) != 0 && strncasecmp(t, PSTR("http://"), 7) != 0 && strncasecmp(t, PSTR("file:///"), 8) != 0)
      return false;
   size_t len = 0;
   out[0] = 0;
   for (const char *p = t; *p; )
   {
      if (p[0] == '%' && p[1] == 's')
      {
         if (!UrlEncode(out, size, len, q, strlen(q), PSTR("/"))) return false;
         p += 2;
      }
      else
      {
         if (len + 1 >= size) return false;
         out[len++] = *p++;
         out[len] = 0;
      }
   }
   return true;
}

// What a file on the card is to a file+tr:// fetch, by its extension: a page,
// text to show as it is, or neither.
enum class FileKind : uint8_t { Page, Text, Other };
static const char PageExts[] PROGMEM = ".htm.html.xhtml.";
static const char TextExts[] PROGMEM = ".txt.text.md.nfo.diz.asc.me.1st.csv.log.ini.cfg.json.xml.";
FLASHMEM static bool ExtIn(const char *dot, const char *list)
{
   const size_t len = strlen(dot);
   for (const char *e = list; e[1]; e += strcspn(e + 1, ".") + 1)
      if (strcspn(e + 1, ".") + 1 == len && strncasecmp(e, dot, len) == 0) return true;
   return false;
}
FLASHMEM static FileKind KindOf(const char *name)
{
   const char *dot = strrchr(name, '.');
   if (!dot || strchr(dot, '/')) return FileKind::Other;
   if (ExtIn(dot, PageExts)) return FileKind::Page;
   if (ExtIn(dot, TextExts)) return FileKind::Text;
   return FileKind::Other;
}

// Plain text as HTML for the browser: "&" and "<" as entities, each line
// ending (CR, LF or CRLF, `cr` carrying a CR from the call before) as <br>.
// Writes at most 5 * n bytes; returns how many.
FLASHMEM static size_t TextToHtml(const uint8_t *in, size_t n, uint8_t *out, bool &cr)
{
   uint8_t *o = out;
   for (size_t i = 0; i < n; i++)
   {
      const uint8_t c = in[i];
      const bool lf = c == '\n' && cr;
      cr = c == '\r';
      if (lf) continue;
      const char *as = c == '&' ? PSTR("&amp;") : c == '<' ? PSTR("&lt;") : (c == '\r' || c == '\n') ? PSTR("<br>") : nullptr;
      if (!as) { *o++ = c; continue; }
      while (*as) *o++ = *as++;
   }
   return o - out;
}
