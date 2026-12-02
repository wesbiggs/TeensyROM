// SPDX-License-Identifier: MIT
// A .zip selected on SD or USB is extracted into a new folder of the same name beside it.
// Unzip/Unzip.h does the work against the callbacks below; this file is the drive and the menu.

FLASHMEM static const char *UnzipDrivePath(UnzipDrive *D, const char *Rel)
{
   snprintf(D->Path + D->RootLen, sizeof D->Path - D->RootLen, "/%s", Rel);
   return D->Path;
}

FLASHMEM static bool UnzipDriveRead(void *Ctx, uint32_t Offset, uint8_t *Buf, uint32_t Len)
{
   UnzipDrive *D = (UnzipDrive *)Ctx;
   return D->Zip.seek(Offset) && (size_t)D->Zip.read(Buf, Len) == Len;
}

FLASHMEM static bool UnzipDriveMakeDir(void *Ctx, const char *Rel)
{
   UnzipDrive *D = (UnzipDrive *)Ctx;
   const char *Path = UnzipDrivePath(D, Rel);
   if (!D->Fs->exists(Path)) return D->Fs->mkdir(Path);
   File Existing = D->Fs->open(Path);
   const bool IsDir = Existing && Existing.isDirectory();
   Existing.close();
   return IsDir;
}

// FILE_WRITE appends to a file that is there already, so a second entry of one name is refused instead
FLASHMEM static bool UnzipDriveCreate(void *Ctx, const char *Rel)
{
   UnzipDrive *D = (UnzipDrive *)Ctx;
   const char *Path = UnzipDrivePath(D, Rel);
   if (D->Fs->exists(Path)) return false;
   D->Out = D->Fs->open(Path, FILE_WRITE);
   return (bool)D->Out;
}

FLASHMEM static bool UnzipDriveWrite(void *Ctx, const uint8_t *Buf, uint32_t Len)
{
   return ((UnzipDrive *)Ctx)->Out.write(Buf, Len) == Len;
}

FLASHMEM static bool UnzipDriveClose(void *Ctx)
{
   ((UnzipDrive *)Ctx)->Out.close();
   return true;
}

// Removes the folder and everything in it. Not recursive: each pass walks down from Path to the first
// leaf it finds, so the stack holds no path per level and only one folder is open at a time.
FLASHMEM static bool UnzipRemoveTree(FS *Fs, char *Path, size_t Size)
{
   const size_t RootLen = strlen(Path);
   for (;;)
   {
      File Dir = Fs->open(Path);
      if (!Dir) return false;
      File Entry = Dir.openNextFile();
      Dir.close();
      if (!Entry)
      {
         if (!Fs->rmdir(Path)) return false;
         if (strlen(Path) == RootLen) return true;
         *strrchr(Path, '/') = 0;
         continue;
      }
      const size_t Len = strlen(Path);
      const bool IsDir = Entry.isDirectory();
      const int Wrote = snprintf(Path + Len, Size - Len, "/%s", Entry.name());
      Entry.close();
      if (Wrote < 0 || (size_t)Wrote >= Size - Len) return false;
      if (IsDir) continue;
      if (!Fs->remove(Path)) return false;
      Path[Len] = 0;
   }
}

FLASHMEM static void UnzipReport(const char *Error)
{
   SendMsgPrintfln(PSTR("%s"), Error);
}

// Every check that can fail runs before the folder is made, and a failure after that removes it
FLASHMEM static bool UnzipInto(UnzipDrive *D, struct UnzipWork *W)
{
   const struct UnzipIO IO = { D, UnzipDriveRead, UnzipDriveMakeDir, UnzipDriveCreate, UnzipDriveWrite, UnzipDriveClose };
   const uint32_t MaxName = sizeof D->Path - D->RootLen - 2;  // the '/' after the folder, the terminator
   const char *Folder = strrchr(D->Path, '/') + 1;
   struct UnzipSummary Sum;
   char Error[UNZIP_ERROR_SIZE];

   if (!UnzipCheck(W, &IO, D->Zip.size(), MaxName, &Sum, Error))
   {
      UnzipReport(Error);
      return false;
   }
   if (D->Fs->exists(D->Path))
   {
      SendMsgPrintfln(PSTR("%s already exists"), Folder);
      return false;
   }
   if (!D->Fs->mkdir(D->Path))
   {
      SendMsgPrintfln(PSTR("Can't make folder %s"), Folder);
      return false;
   }
   SendMsgPrintfln(PSTR("Extracting %lu files, %luK"), (unsigned long)Sum.Files,
                   (unsigned long)(Sum.Bytes / 1024 + (Sum.Bytes % 1024 != 0)));
   if (UnzipWrite(W, &IO, D->Zip.size(), MaxName, &Sum, Error)) return true;

   if (D->Out) D->Out.close();
   UnzipReport(Error);
   D->Path[D->RootLen] = 0;
   if (!UnzipRemoveTree(D->Fs, D->Path, sizeof D->Path))
      SendMsgPrintfln(PSTR("Couldn't remove the partial folder"));
   return false;
}

FLASHMEM void DoUnzip(FS *sourceFS, const char *ZipPath)
{
   UnzipDrive D;
   D.Fs = sourceFS;
   // The item type says the name ends in ".zip"
   D.RootLen = strrchr(ZipPath, '.') - ZipPath;
   memcpy(D.Path, ZipPath, D.RootLen);
   D.Path[D.RootLen] = 0;
   const char *Folder = strrchr(D.Path, '/') + 1;
   SendMsgPrintfln(PSTR("Unzip to %s/"), Folder);

   D.Zip = sourceFS->open(ZipPath, FILE_READ);
   if (!D.Zip)
   {
      SendMsgPrintfln(PSTR("Can't open the zip"));
      return;
   }
   // The window and tables come from the RAM2 heap, only for as long as this runs
   struct UnzipWork *W = (struct UnzipWork *)malloc(sizeof *W);
   if (!W)
   {
      D.Zip.close();
      SendMsgPrintfln(PSTR("Not enough memory to unzip"));
      return;
   }
   const bool Done = UnzipInto(&D, W);
   D.Path[D.RootLen] = 0;  // back to the folder alone, for Folder
   free(W);
   D.Zip.close();
   if (!Done) return;

   char FolderItem[MaxItemNameLength + 2];
   snprintf(FolderItem, sizeof FolderItem, "/%s", Folder);
   SendMsgPrintfln(PSTR("Done"));
   LoadDirectory(sourceFS);
   for (uint16_t Idx = 0; Idx < NumDrvDirMenuItems; Idx++)
      if (strcmp(DriveDirMenu[Idx].Name, FolderItem) == 0) SetCursorToItemNum(Idx);
}
