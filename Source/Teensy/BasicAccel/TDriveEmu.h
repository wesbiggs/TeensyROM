// SPDX-License-Identifier: MIT
//
// The boot-to-emulation mode's own part, between BasicEmu.h and TDrive's drive (tdrive_io.h):
// IOH_TDriveEmu.c runs it on the TR+, tools/basic-accel/emu_tdrive.c on the host.
//
// The KERNAL is TDrive's (TD_KernalPatch over the C64's own). Its mailbox ($DE10-$DE1A) and window
// ($DF80-$DFFF) are answered here, from C, and a command is done before the KERNAL reads STAT, so
// a LOAD or SAVE on TDrive's devices never hands the bus back to the 6510. Nothing else answers
// IO1 or IO2.
//
// The includer has included BasicEmu.h and the drive (tdrive_io.c) already, and:
//   - points TDriveEmu.V at its drive, devices set, with TDriveEmuDmaWrite and TDriveEmuDmaRead
//     as its DMA host;
//   - asks TDriveEmuRead and TDriveEmuWrite first, in BasicEmuBusRead and BasicEmuBusWrite;
//   - starts the 6502 with TDriveEmuReset, and calls TDriveEmuStep whenever BasicEmuRun stops
//     on the JAM at TDRIVE_EMU_MAIN, after typing a line there if it wants (TDriveEmuWaiting,
//     TDriveEmuType); and at TDRIVE_EMU_LINE, if it set that trap too (TDriveEmuTrapLine).
#ifndef TDRIVE_EMU_H
#define TDRIVE_EMU_H

#define TDRIVE_EMU_MBOX 0xde10                     // TD_MboxBase in IOH_TDrive.c
#define TDRIVE_EMU_WINDOW (0xdf00 + VIO_WIN_OFS)
#define TDRIVE_EMU_MAIN 0xa480                     // BASIC's main loop, where it asks for a line
#define TDRIVE_EMU_LINE 0xa486                     // the main loop, just after INLIN took the line
#define TDRIVE_EMU_KEYS 10                         // the KERNAL's keyboard buffer, $0277-$0280

typedef struct {
   vio_t *V;
   bool Booted;        // BASIC has asked for its first line
   uint8_t MainByte;   // the ROM byte the trap at TDRIVE_EMU_MAIN covers
   uint8_t LineByte;   // and at TDRIVE_EMU_LINE, while LineTrap
   bool LineTrap;
   uint32_t Commands;  // mailbox commands answered
} TDriveEmuState;

static TDriveEmuState TDriveEmu;

// The KERNAL's PAL test (CINT's end, $FF5E) waits for raster line 0, then reads whether the VIC
// passed line 311 since the screen editor set the compare. On the 6502 here that setup can end
// in the same frame, and the test then finds NTSC on a PAL machine (EmuBench.h boots slowly for
// it). The TR times PHI2, so the copy of the ROM stores the answer instead. False, the ROM left
// as it is, where its bytes there differ.
static const uint8_t TDriveEmuPalTest[16] BASIC_EMU_CONST = {
   0xad, 0x12, 0xd0, 0xd0, 0xfb, 0xad, 0x19, 0xd0, 0x29, 0x01, 0x8d, 0xa6, 0x02, 0x4c, 0xdd, 0xfd,
};

static BASIC_EMU_FN __attribute__((unused)) bool TDriveEmuSetPal(uint8_t Kernal[0x2000], bool Pal)
{
   uint8_t *At = &Kernal[0xff5e - 0xe000];
   if (memcmp(At, TDriveEmuPalTest, sizeof TDriveEmuPalTest)) return false;
   const uint8_t Store[8] = { 0xa9, (uint8_t)(Pal ? 1 : 0), 0x8d, 0xa6, 0x02, 0x4c, 0xdd, 0xfd };  // LDA # / STA $02A6 / JMP $FDDD
   memcpy(At, Store, sizeof Store);
   return true;
}

// The patched cold start asks for the TR menu once it reads both ID registers. ID1 reads as the
// floating bus until BASIC is up, so a SYS 64738 from then on leaves, as under the TDrive
// handler; ID0 alone is the KERNAL's test that the drive is there.
CPU6502_INLINE bool TDriveEmuRead(uint16_t Addr, uint8_t *Value)
{
   if (Addr < 0xde00 || Addr >= 0xe000) return false;
   if (Addr >= TDRIVE_EMU_MBOX && Addr < TDRIVE_EMU_MBOX + VIO_NREGS)
   {
      uint8_t Off = (uint8_t)(Addr - TDRIVE_EMU_MBOX);
      *Value = (Off == VIO_ID1 && !TDriveEmu.Booted) ? 0xde : vio_io1_read(TDriveEmu.V->h, Off);
   }
   else if (Addr >= TDRIVE_EMU_WINDOW) *Value = vio_io2_read(TDriveEmu.V->h, (uint8_t)(Addr - TDRIVE_EMU_WINDOW));
   else *Value = 0xde;
   return true;
}

// 0: not IO1 or IO2; 1: taken; 2: taken, and a mailbox command was answered
CPU6502_INLINE int TDriveEmuWrite(uint16_t Addr, uint8_t Value)
{
   if (Addr < 0xde00 || Addr >= 0xe000) return 0;
   if (Addr >= TDRIVE_EMU_MBOX && Addr < TDRIVE_EMU_MBOX + VIO_NREGS)
   {
      uint8_t Off = (uint8_t)(Addr - TDRIVE_EMU_MBOX);
      vio_io1_write(TDriveEmu.V->h, Off, Value);
      if (Off != VIO_CMD) return 1;
      TDriveEmu.Commands++;
      vio_poll(TDriveEmu.V);
      return 2;
   }
   if (Addr >= TDRIVE_EMU_WINDOW) vio_io2_write(TDriveEmu.V->h, (uint8_t)(Addr - TDRIVE_EMU_WINDOW), Value);
   return 1;
}

// The drive's DMA host: the C64's RAM is the copy here
static BASIC_EMU_FN __attribute__((unused)) int TDriveEmuDmaWrite(void *Ctx, uint16_t Addr, const uint8_t *Buf, uint16_t Len)
{
   (void)Ctx;
   for (uint32_t i = 0; i < Len; i++)
   {
      uint16_t At = (uint16_t)(Addr + i);
      BasicEmu.Ram[At] = Buf[i];
      BasicEmuMarkDirty(At);
   }
   return 1;
}

static BASIC_EMU_FN __attribute__((unused)) int TDriveEmuDmaRead(void *Ctx, uint16_t Addr, uint8_t *Buf, uint16_t Len)
{
   (void)Ctx;
   for (uint32_t i = 0; i < Len; i++) Buf[i] = BasicEmu.Ram[(uint16_t)(Addr + i)];
   return 1;
}

// From the reset vector, with the trap on BASIC's main loop
static BASIC_EMU_FN __attribute__((unused)) void TDriveEmuReset(Cpu6502 *Cpu)
{
   TDriveEmu.Booted = false;
   TDriveEmu.LineTrap = false;
   TDriveEmu.MainByte = BasicEmu.Basic[TDRIVE_EMU_MAIN - 0xa000];
   BasicEmuPatchBasic(TDRIVE_EMU_MAIN, 0x02);
   memset(Cpu, 0, sizeof *Cpu);
   Cpu6502Reset(Cpu);
}

// At the trap: BASIC has taken every key typed before, so a line may be typed. An IRQ can come
// between the trap and the instruction it covers, and the trap is then met again.
CPU6502_INLINE bool TDriveEmuWaiting(void) { return BasicEmu.Ram[0xc6] == 0; }

// Line and a CR into the keyboard buffer: TDRIVE_EMU_KEYS - 1 keys at most
static BASIC_EMU_FN __attribute__((unused)) void TDriveEmuType(const char *Line)
{
   size_t Len = strlen(Line);
   if (Len > TDRIVE_EMU_KEYS - 1) Len = TDRIVE_EMU_KEYS - 1;
   memcpy(&BasicEmu.Ram[0x277], Line, Len);
   BasicEmu.Ram[0x277 + Len] = '\r';
   BasicEmu.Ram[0xc6] = (uint8_t)(Len + 1);
}

// A program at $0801 as a LOAD leaves it, VARTAB after it; false if it would not fit below $A000
static BASIC_EMU_FN __attribute__((unused)) bool TDriveEmuPutProgram(const uint8_t *Text, uint16_t Len)
{
   uint32_t End = 0x801u + Len;
   if (End > 0xa000) return false;
   for (uint32_t i = 0; i < Len; i++)
   {
      BasicEmu.Ram[0x801 + i] = Text[i];
      BasicEmuMarkDirty((uint16_t)(0x801 + i));
   }
   BasicEmu.Ram[0x2d] = (uint8_t)End;
   BasicEmu.Ram[0x2e] = (uint8_t)(End >> 8);
   return true;
}

// After TDriveEmuReset: also stop where a line typed starts to run
static BASIC_EMU_FN __attribute__((unused)) void TDriveEmuTrapLine(void)
{
   TDriveEmu.LineByte = BasicEmu.Basic[TDRIVE_EMU_LINE - 0xa000];
   BasicEmuPatchBasic(TDRIVE_EMU_LINE, 0x02);
   TDriveEmu.LineTrap = true;
}

// Runs the instruction the trap at PC covers, and sets the trap again
static BASIC_EMU_FN __attribute__((unused)) void TDriveEmuStep(Cpu6502 *Cpu)
{
   const uint16_t At = Cpu->PC;
   if (At == TDRIVE_EMU_MAIN)
   {
      TDriveEmu.Booted = true;
      BasicEmuPatchBasic(At, TDriveEmu.MainByte);
   }
   else BasicEmuPatchBasic(At, TDriveEmu.LineByte);
   BasicEmuRun(Cpu, Cpu->Cycles + 1);
   BasicEmuPatchBasic(At, 0x02);
}

#endif
