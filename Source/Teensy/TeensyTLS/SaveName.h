// SPDX-License-Identifier: MIT
//
// Where a download's file name comes from, in a header of its own so
// Source/Teensy/tests/teensytls-name.test.js can hold it to the servers' forms.
#pragma once
#include <stddef.h>
#include <string.h>
#include <strings.h>

static constexpr size_t MaxNameLen = 255;   // a FAT long file name

// A name the card can take as one file in Dir: printable ASCII, no character
// FAT refuses. Content-Disposition comes from the network, so its "../x" or a
// control character is refused here, not passed to SD. SdFat drops leading
// spaces and trailing dots and spaces, so " x" and "x." would open x and get
// past NameReserved's compare; refusing them also refuses "." and "..".
FLASHMEM static bool SavableName(const char *name, size_t len)
{
   if (len == 0 || len > MaxNameLen || name[0] == ' ' || name[len - 1] == ' ' || name[len - 1] == '.') return false;
   for (size_t i = 0; i < len; i++)
   {
      const char c = name[i];
      if (c < ' ' || c >= 0x7F || strchr("/\\:*?\"<>|", c)) return false;
   }
   return true;
}

// The last segment of a URL path, before any query or fragment.
FLASHMEM static const char *UrlFileName(const char *path, size_t &len)
{
   const char *end = path + strcspn(path, "?#");
   const char *name = end;
   while (name > path && name[-1] != '/') name--;
   len = end - name;
   return name;
}

// Content-Disposition's filename parameter, quoted or not, or nullptr when it
// has none. csdb.dk and GitHub's release asset host both send one; the RFC 5987
// filename*= form is not read, so a response with only that keeps the URL's name.
FLASHMEM static const char *DispositionFileName(const char *value, size_t &len)
{
   for (const char *p = value; *p; p += strcspn(p, ";"))
   {
      p += strspn(p, " \t;");
      if (strncasecmp(p, "filename", 8) != 0) continue;
      const char *v = p + 8;
      v += strspn(v, " \t");
      if (*v != '=') continue;
      v++;
      v += strspn(v, " \t");
      if (*v == '"')
      {
         v++;
         len = strcspn(v, "\"");
         if (v[len] != '"') return nullptr;
      }
      else len = strcspn(v, "; \t");
      return v;
   }
   return nullptr;
}
