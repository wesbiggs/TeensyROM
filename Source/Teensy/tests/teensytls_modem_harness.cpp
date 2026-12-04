// SPDX-License-Identifier: MIT
// teensytls_modem_harness: the TeensyTLS modem's ModemText.h, driven from stdin one command a line:
//   petscii            prints HostToPETSCII of 0..127, one decimal value a line
//   case HEX           prints CaseKept of the key HEX, as a decimal value
//   stored N HEX       prints 1 if TypedKeyStored takes the key HEX at offset N, else 0
//   size N          prints 1 if PrgSizeFits takes a file of N bytes, else 0
//   place LOAD LEN     prints 1 if PrgPlaceFits takes the load address and length (hex), else 0
//   strip CHUNK HEX    prints, in hex, what HtmlStrip makes of the bytes HEX fed CHUNK at a time;
//                      exits 3 if a call writes past its 2 * n + Slack bound
//   text VALUE         prints 1 if TextContent takes the Content-Type value VALUE as a page, else 0
//   html SIZE TEXT     prints HtmlText of TEXT into SIZE bytes; exits 3 if it writes past them
//   number SIZE N NAME prints NumberedName of NAME and N into SIZE bytes, or "-" if it fails;
//                      exits 3 if it writes past them
//   decode PLUS TEXT   prints PercentDecode of TEXT (PLUS 1 to take "+" as a space), or "-"
//   rewrite SIZE QUERY prints Rewrite of QUERY into SIZE bytes, or "-"; exits 3 past them
//   kind NAME          prints KindOf NAME: 0 a page, 1 text, 2 neither
//   text2html TEXT     prints TextToHtml of TEXT, with "\r" and "\n" in it as CR and LF,
//                      fed a byte at a time; exits 3 past its 5 * n bound
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <vector>

#define FLASHMEM
#define PROGMEM
#define PSTR(s) (s)
#include "../TeensyTLS/ModemText.h"
#include "../TeensyTLS/HtmlStrip.h"

int main()
{
   static char line[1 << 20];
   while (fgets(line, sizeof(line), stdin))
   {
      char cmd[16];
      if (sscanf(line, "%15s", cmd) != 1) continue;
      if (!strcmp(cmd, "petscii"))
      {
         for (unsigned c = 0; c < 128; c++) printf("%u\n", HostToPETSCII(c));
      }
      else if (!strcmp(cmd, "case"))
      {
         unsigned key;
         if (sscanf(line + 4, "%x", &key) != 1) return 2;
         printf("%u\n", (unsigned)(uint8_t)CaseKept(key));
      }
      else if (!strcmp(cmd, "stored"))
      {
         unsigned offset, key;
         if (sscanf(line + 6, "%u %x", &offset, &key) != 2) return 2;
         printf("%d\n", TypedKeyStored(offset, key));
      }
      else if (!strcmp(cmd, "size"))
      {
         unsigned long size;
         if (sscanf(line + 4, "%lu", &size) != 1) return 2;
         printf("%d\n", PrgSizeFits(size));
      }
      else if (!strcmp(cmd, "place"))
      {
         unsigned load, len;
         if (sscanf(line + 5, "%x %x", &load, &len) != 2) return 2;
         printf("%d\n", PrgPlaceFits(load, len));
      }
      else if (!strcmp(cmd, "strip"))
      {
         unsigned chunk;
         int at;
         if (sscanf(line + 5, "%u %n", &chunk, &at) != 1 || chunk == 0) return 2;
         std::vector<uint8_t> in;
         for (const char *h = line + 5 + at; h[0] && h[1] && h[0] != '\n'; h += 2)
         {
            unsigned byte;
            if (sscanf(h, "%2x", &byte) != 1) return 2;
            in.push_back(byte);
         }
         static HtmlStrip strip;
         strip.reset();
         std::vector<uint8_t> out(2 * chunk + HtmlStrip::Slack);
         for (size_t pos = 0; pos < in.size(); pos += chunk)
         {
            const size_t n = in.size() - pos < chunk ? in.size() - pos : chunk;
            const size_t got = strip.run(in.data() + pos, n, out.data());
            if (got > 2 * n + HtmlStrip::Slack) return 3;
            for (size_t i = 0; i < got; i++) printf("%02x", out[i]);
         }
         printf("\n");
      }
      else if (!strcmp(cmd, "text"))
      {
         line[strcspn(line, "\n")] = 0;
         printf("%d\n", TextContent(line + 4));
      }
      else if (!strcmp(cmd, "html"))
      {
         unsigned size;
         int at;
         if (sscanf(line + 4, "%u %n", &size, &at) != 1 || size == 0 || size > 512) return 2;
         line[strcspn(line, "\n")] = 0;
         char out[512 + 1];
         memset(out, 0x55, sizeof(out));
         const size_t len = HtmlText(out, size, line + 4 + at);
         if (len != strlen(out) || len >= size || out[size] != 0x55) return 3;
         printf("%s\n", out);
      }
      else if (!strcmp(cmd, "number"))
      {
         unsigned size, n;
         int at;
         if (sscanf(line + 6, "%u %u %n", &size, &n, &at) != 2 || size == 0 || size > 512) return 2;
         line[strcspn(line, "\n")] = 0;
         char out[512 + 1];
         memset(out, 0x55, sizeof(out));
         if (!NumberedName(out, size, line + 6 + at, n)) { printf("-\n"); continue; }
         if (strlen(out) >= size || out[size] != 0x55) return 3;
         printf("%s\n", out);
      }
      else if (!strcmp(cmd, "decode"))
      {
         int plus, at;
         if (sscanf(line + 6, "%d %n", &plus, &at) != 1) return 2;
         line[strcspn(line, "\n")] = 0;
         char *text = line + 6 + at;
         printf("%s\n", PercentDecode(text, plus) ? text : "-");
      }
      else if (!strcmp(cmd, "rewrite"))
      {
         unsigned size;
         int at;
         if (sscanf(line + 7, "%u %n", &size, &at) != 1 || size == 0 || size > 512) return 2;
         line[strcspn(line, "\n")] = 0;
         char out[512 + 1];
         memset(out, 0x55, sizeof(out));
         if (!Rewrite(out, size, line + 7 + at)) { printf("-\n"); continue; }
         if (strlen(out) >= size || out[size] != 0x55) return 3;
         printf("%s\n", out);
      }
      else if (!strcmp(cmd, "kind"))
      {
         line[strcspn(line, "\n")] = 0;
         printf("%d\n", (int)KindOf(line + 5));
      }
      else if (!strcmp(cmd, "text2html"))
      {
         line[strcspn(line, "\n")] = 0;
         std::vector<uint8_t> in;
         for (const char *c = line + 10; *c; c++)
         {
            if (c[0] == '\\' && (c[1] == 'r' || c[1] == 'n')) { in.push_back(c[1] == 'r' ? '\r' : '\n'); c++; }
            else in.push_back(*c);
         }
         bool cr = false;
         for (uint8_t byte : in)
         {
            uint8_t out[6];
            const size_t n = TextToHtml(&byte, 1, out, cr);
            if (n > 5) return 3;
            fwrite(out, 1, n, stdout);
         }
         printf("\n");
      }
      else return 2;
   }
   return 0;
}
