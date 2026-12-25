// SPDX-License-Identifier: MIT
//
// TeensyCPU's own part, between BasicEmu.h and TDrive's drive (tdrive_io.h):
// IOH_TeensyCPU.c runs it on the TR+, tools/basic-accel/emu_teensycpu.c on the host.
//
// The KERNAL is TDrive's (TD_KernalPatch over the C64's own). Its mailbox ($DE0A-$DE11), window
// ($DF80-$DFFF) and Multi IO's descriptor ($DF38-$DF3D) are answered here, from C, and a command is done before the KERNAL reads STAT, so
// a LOAD or SAVE on TDrive's devices never hands the bus back to the 6510. Nothing else answers
// IO1 or IO2.
//
// The includer has included BasicEmu.h and the drive (tdrive_io.c) already, and:
//   - points TeensyCPU.V at its drive, devices set, with TeensyCPUDmaWrite and TeensyCPUDmaRead
//     as its DMA host;
//   - asks TeensyCPURead and TeensyCPUWrite first, in BasicEmuBusRead and BasicEmuBusWrite;
//   - starts the 6502 with TeensyCPUReset, and calls TeensyCPUStep whenever BasicEmuRun stops
//     on the JAM at TEENSY_CPU_MAIN, after typing a line there if it wants (TeensyCPUWaiting,
//     TeensyCPUType); and at TEENSY_CPU_LINE, if it set that trap too (TeensyCPUTrapLine).
#ifndef TEENSY_CPU_H
#define TEENSY_CPU_H

#define TEENSY_CPU_MBOX 0xde0a                     // TD_MboxBase in IOH_TDrive.c, the Multi IO layout's spot
#define TEENSY_CPU_DESC 0xdf38                     // Multi IO's descriptor (IOS_DescBase in IOServices.h)
#define TEENSY_CPU_DESC_REGS 6
#define TEENSY_CPU_WINDOW (0xdf00 + VIO_WIN_OFS)
#define TEENSY_CPU_MAIN 0xa480                     // BASIC's main loop, where it asks for a line
#define TEENSY_CPU_LINE 0xa486                     // the main loop, just after INLIN took the line
#define TEENSY_CPU_KEYS 10                         // the KERNAL's keyboard buffer, $0277-$0280

typedef struct {
   vio_t *V;
   bool Booted;        // BASIC has asked for its first line
   uint8_t MainByte;   // the ROM byte the trap at TEENSY_CPU_MAIN covers
   uint8_t LineByte;   // and at TEENSY_CPU_LINE, while LineTrap
   bool LineTrap;
   uint32_t Commands;  // mailbox commands answered
   uint8_t Desc[TEENSY_CPU_DESC_REGS];   // what the descriptor answers, filled by the includer (IOS_DescFill on the TR+)
} TeensyCPUState;

static TeensyCPUState TeensyCPU;

// The KERNAL's PAL test (CINT's end, $FF5E) waits for raster line 0, then reads whether the VIC
// passed line 311 since the screen editor set the compare. On the 6502 here that setup can end
// in the same frame, and the test then finds NTSC on a PAL machine (EmuBench.h boots slowly for
// it). The TR times PHI2, so the copy of the ROM stores the answer instead. False, the ROM left
// as it is, where its bytes there differ.
static const uint8_t TeensyCPUPalTest[16] BASIC_EMU_CONST = {
   0xad, 0x12, 0xd0, 0xd0, 0xfb, 0xad, 0x19, 0xd0, 0x29, 0x01, 0x8d, 0xa6, 0x02, 0x4c, 0xdd, 0xfd,
};

static BASIC_EMU_FN __attribute__((unused)) bool TeensyCPUSetPal(uint8_t Kernal[0x2000], bool Pal)
{
   uint8_t *At = &Kernal[0xff5e - 0xe000];
   if (memcmp(At, TeensyCPUPalTest, sizeof TeensyCPUPalTest)) return false;
   const uint8_t Store[8] = { 0xa9, (uint8_t)(Pal ? 1 : 0), 0x8d, 0xa6, 0x02, 0x4c, 0xdd, 0xfd };  // LDA # / STA $02A6 / JMP $FDDD
   memcpy(At, Store, sizeof Store);
   return true;
}

// The patched cold start asks for the TR menu once the descriptor reads "TR" (rst_hook in
// teensyrom-tdrive's patches/tdrive.s). The "R" reads as the floating bus ($DF, the last byte
// IO2 held) until BASIC is up, so a SYS 64738 from then on leaves, as under the TDrive handler;
// the "T" alone is the KERNAL's test that the drive is there (td_here).
CPU6502_INLINE bool TeensyCPURead(uint16_t Addr, uint8_t *Value)
{
   if (Addr < 0xde00 || Addr >= 0xe000) return false;
   if (Addr >= TEENSY_CPU_MBOX && Addr < TEENSY_CPU_MBOX + VIO_NREGS)
   {
      uint8_t Off = (uint8_t)(Addr - TEENSY_CPU_MBOX);
      *Value = vio_io1_read(TeensyCPU.V->h, Off);
   }
   else if (Addr >= TEENSY_CPU_DESC && Addr < TEENSY_CPU_DESC + TEENSY_CPU_DESC_REGS)
   {
      uint8_t Off = (uint8_t)(Addr - TEENSY_CPU_DESC);
      *Value = (Off == 1 && !TeensyCPU.Booted) ? 0xdf : TeensyCPU.Desc[Off];
   }
   else if (Addr >= TEENSY_CPU_WINDOW) *Value = vio_io2_read(TeensyCPU.V->h, (uint8_t)(Addr - TEENSY_CPU_WINDOW));
   else *Value = 0xde;
   return true;
}

// 0: not IO1 or IO2; 1: taken; 2: taken, and a mailbox command was answered
CPU6502_INLINE int TeensyCPUWrite(uint16_t Addr, uint8_t Value)
{
   if (Addr < 0xde00 || Addr >= 0xe000) return 0;
   if (Addr >= TEENSY_CPU_MBOX && Addr < TEENSY_CPU_MBOX + VIO_NREGS)
   {
      uint8_t Off = (uint8_t)(Addr - TEENSY_CPU_MBOX);
      vio_io1_write(TeensyCPU.V->h, Off, Value);
      if (Off != VIO_CMD) return 1;
      TeensyCPU.Commands++;
      vio_poll(TeensyCPU.V);
      return 2;
   }
   if (Addr >= TEENSY_CPU_WINDOW) vio_io2_write(TeensyCPU.V->h, (uint8_t)(Addr - TEENSY_CPU_WINDOW), Value);
   return 1;
}

// The drive's DMA host: the C64's RAM is the copy here
static BASIC_EMU_FN __attribute__((unused)) int TeensyCPUDmaWrite(void *Ctx, uint16_t Addr, const uint8_t *Buf, uint16_t Len)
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

static BASIC_EMU_FN __attribute__((unused)) int TeensyCPUDmaRead(void *Ctx, uint16_t Addr, uint8_t *Buf, uint16_t Len)
{
   (void)Ctx;
   for (uint32_t i = 0; i < Len; i++) Buf[i] = BasicEmu.Ram[(uint16_t)(Addr + i)];
   return 1;
}

// From the reset vector, with the trap on BASIC's main loop
static BASIC_EMU_FN __attribute__((unused)) void TeensyCPUReset(Cpu6502 *Cpu)
{
   TeensyCPU.Booted = false;
   TeensyCPU.LineTrap = false;
   TeensyCPU.MainByte = BasicEmu.Basic[TEENSY_CPU_MAIN - 0xa000];
   BasicEmuPatchBasic(TEENSY_CPU_MAIN, 0x02);
   memset(Cpu, 0, sizeof *Cpu);
   Cpu6502Reset(Cpu);
}

// At the trap: BASIC has taken every key typed before, so a line may be typed. An IRQ can come
// between the trap and the instruction it covers, and the trap is then met again.
CPU6502_INLINE bool TeensyCPUWaiting(void) { return BasicEmu.Ram[0xc6] == 0; }

// Line and a CR into the keyboard buffer: TEENSY_CPU_KEYS - 1 keys at most
static BASIC_EMU_FN __attribute__((unused)) void TeensyCPUType(const char *Line)
{
   size_t Len = strlen(Line);
   if (Len > TEENSY_CPU_KEYS - 1) Len = TEENSY_CPU_KEYS - 1;
   memcpy(&BasicEmu.Ram[0x277], Line, Len);
   BasicEmu.Ram[0x277 + Len] = '\r';
   BasicEmu.Ram[0xc6] = (uint8_t)(Len + 1);
}

// A program at $0801 as a LOAD leaves it, VARTAB after it; false if it would not fit below $A000
static BASIC_EMU_FN __attribute__((unused)) bool TeensyCPUPutProgram(const uint8_t *Text, uint16_t Len)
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

// After TeensyCPUReset: also stop where a line typed starts to run
static BASIC_EMU_FN __attribute__((unused)) void TeensyCPUTrapLine(void)
{
   TeensyCPU.LineByte = BasicEmu.Basic[TEENSY_CPU_LINE - 0xa000];
   BasicEmuPatchBasic(TEENSY_CPU_LINE, 0x02);
   TeensyCPU.LineTrap = true;
}

// Runs the instruction the trap at PC covers, and sets the trap again
static BASIC_EMU_FN __attribute__((unused)) void TeensyCPUStep(Cpu6502 *Cpu)
{
   const uint16_t At = Cpu->PC;
   if (At == TEENSY_CPU_MAIN)
   {
      TeensyCPU.Booted = true;
      BasicEmuPatchBasic(At, TeensyCPU.MainByte);
   }
   else BasicEmuPatchBasic(At, TeensyCPU.LineByte);
   BasicEmuRun(Cpu, Cpu->Cycles + 1);
   BasicEmuPatchBasic(At, 0x02);
}

#endif
