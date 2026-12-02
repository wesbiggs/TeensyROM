// SPDX-License-Identifier: MIT
// teensytls_name_harness: WebGet's SaveName.h, driven from stdin one command a line:
//   url PATH           prints the last segment UrlFileName takes from PATH
//   disposition VALUE  prints the name DispositionFileName takes from VALUE, or "-" for none
//   savable NAME       prints 1 if SavableName takes NAME, else 0
// Each output is one line in brackets, so an empty name still shows.
#include <cstdio>
#include <cstring>

#define FLASHMEM
#include "../TeensyTLS/SaveName.h"

int main()
{
   char line[1024];
   while (fgets(line, sizeof(line), stdin))
   {
      line[strcspn(line, "\n")] = 0;
      const char *arg = strchr(line, ' ');
      arg = arg ? arg + 1 : "";
      size_t len = 0;
      if (!strncmp(line, "url ", 4))
      {
         const char *name = UrlFileName(arg, len);
         printf("[%.*s]\n", (int)len, name);
      }
      else if (!strncmp(line, "disposition ", 12))
      {
         const char *name = DispositionFileName(arg, len);
         if (name) printf("[%.*s]\n", (int)len, name); else printf("-\n");
      }
      else if (!strncmp(line, "savable ", 8)) printf("[%d]\n", SavableName(arg, strlen(arg)));
      else return 2;
   }
   return 0;
}
