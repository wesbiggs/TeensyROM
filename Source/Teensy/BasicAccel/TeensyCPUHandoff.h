// SPDX-License-Identifier: MIT
//
// The 6502 code that moves a running program between the C64's 6510 and TeensyCPU's 6502, both
// ways, and the registers it carries. IOH_TeensyCPU.c drives it by DMA; tests/handoff_harness.c
// runs it on Cpu6502.h.
//
// The park routine, at TEENSY_CPU_PARK_AT in RAM the VIC never sees ($1000-$1FFF of banks 0 and
// 2), is entered by an NMI, through the KERNAL's $FE43 (SEI, JMP ($0318)) or the RAM vector at
// $FFFA. It pushes A, the 6510's $00 and $01, X and Y, keeps S at TEENSY_CPU_PARK_S and counts
// itself in at TEENSY_CPU_PARK_COUNT. Its loop then reads nothing but itself and those bytes, so
// a DMA that holds it at once always stops it on a read, and it sets $01's low bits to
// TEENSY_CPU_PARK_PORT's: 7 ($37) while TeensyCPU's I/O goes to the bus, 4 ($34) while DMA reaches
// the RAM under I/O and the ROMs. The port's other bits are input or the cassette's, so only the
// low three are compared; otherwise the loop would store $01 on every pass.
//
// The resume code is served from IO2 ($DF50-$DF6F, a gap in the Multi IO layout that no service beside
// TeensyCPU answers), where the TeensyROM can change it between two of the 6510's reads: an NMI through $0318 brings the parked 6510 to TEENSY_CPU_STUB_AT, which
// counts itself in at TEENSY_CPU_STUB_COUNT and spins on a JMP to itself, reading only. Once DMA
// has written the program's RAM back (the park routine's bytes and the vectors included), the
// spin's low operand byte is changed and the 6510 runs on into the registers. $01 is stored last,
// from a tail on the stack page below the RTI frame, since the IO2 page may be banked out by it.
#ifndef TEENSY_CPU_HANDOFF_H
#define TEENSY_CPU_HANDOFF_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifndef BASIC_EMU_FN
#define BASIC_EMU_FN
#endif
#ifndef TEENSY_CPU_HANDOFF_CONST
#define TEENSY_CPU_HANDOFF_CONST
#endif

#define TEENSY_CPU_PARK_AT     0x1fd0
#define TEENSY_CPU_PARK_LEN    48
#define TEENSY_CPU_STUB_COUNT  0x1ffc   // counted by the resume code's entry
#define TEENSY_CPU_PARK_S      0x1ffd   // S after the park routine's pushes
#define TEENSY_CPU_PARK_PORT   0x1ffe   // $01's low three bits, which the loop keeps
#define TEENSY_CPU_PARK_COUNT  0x1fff   // one more for each NMI taken
#define TEENSY_CPU_PARK_IO     7        // $37: I/O, BASIC and the KERNAL in
#define TEENSY_CPU_PARK_RAM    4        // $34: RAM everywhere

#define TEENSY_CPU_STUB_AT     0xdf50
#define TEENSY_CPU_STUB_SPIN   4        // the spin's low operand byte, in the stub
#define TEENSY_CPU_STUB_GO     ((TEENSY_CPU_STUB_AT + 6) & 0xff)   // what it becomes: the code after the spin
#define TEENSY_CPU_STUB_LEN    32       // IO2 $50-$6F; the code is 22 bytes, the rest NOPs
#define TEENSY_CPU_TAIL_LEN    5

// In flash on the board: copy it to RAM before a DMA sends it, since the bus ISR reads the buffer.
static const uint8_t TeensyCPUParkCode[TEENSY_CPU_PARK_LEN] TEENSY_CPU_HANDOFF_CONST = {
   0x48,                    // $1FD0 PHA
   0xa5, 0x00, 0x48,        //       LDA $00 / PHA
   0xa5, 0x01, 0x48,        //       LDA $01 / PHA
   0x8a, 0x48,              //       TXA / PHA
   0x98, 0x48,              //       TYA / PHA
   0xa9, 0x2f, 0x85, 0x00,  //       LDA #$2F / STA $00: the KERNAL's DDR, so the loop's stores reach the lines
   0xba,                    //       TSX
   0x8e, 0xfd, 0x1f,        //       STX $1FFD
   0xee, 0xff, 0x1f,        //       INC $1FFF
   0xa5, 0x01,              // $1FE6 LDA $01
   0x29, 0x07,              //       AND #7
   0xcd, 0xfe, 0x1f,        //       CMP $1FFE
   0xf0, 0xf7,              //       BEQ $1FE6
   0xad, 0xfe, 0x1f,        //       LDA $1FFE
   0x09, 0x30,              //       ORA #$30
   0x85, 0x01,              //       STA $01
   0x4c, 0xe6, 0x1f,        //       JMP $1FE6
   0, 0, 0,                 // $1FF9
   0,                       // $1FFC TEENSY_CPU_STUB_COUNT
   0,                       // $1FFD TEENSY_CPU_PARK_S
   TEENSY_CPU_PARK_IO,      // $1FFE TEENSY_CPU_PARK_PORT
   0,                       // $1FFF TEENSY_CPU_PARK_COUNT
};

typedef struct {
   uint16_t PC;
   uint8_t A, X, Y, S, P;
   uint8_t Ddr, Port;   // the 6510's $00 and $01
} TeensyCPURegs;

// The park routine's pushes and the NMI's frame, Stack[0] at S + 1 as TEENSY_CPU_PARK_S left it:
// Y, X, $01, $00, A, then P, PCL and PCH. The program's S is above them.
static BASIC_EMU_FN __attribute__((unused)) void TeensyCPUParkRegs(uint8_t S, const uint8_t Stack[8], TeensyCPURegs *R)
{
   R->Y = Stack[0];
   R->X = Stack[1];
   R->Port = Stack[2];
   R->Ddr = Stack[3];
   R->A = Stack[4];
   R->P = (uint8_t)((Stack[5] & ~0x10) | 0x20);
   R->PC = (uint16_t)(Stack[6] | Stack[7] << 8);
   R->S = (uint8_t)(S + 8);
}

// The resume code for R: TEENSY_CPU_STUB_LEN bytes of IO2 from TEENSY_CPU_STUB_AT (Stub), and the RTI frame and tail for the stack page
// (Frame at *FrameAt: P, PCL, PCH; Tail at *TailAt). False if R's S leaves no room below it for
// both without wrapping onto the top of the stack page.
static BASIC_EMU_FN __attribute__((unused)) bool TeensyCPUResumeCode(const TeensyCPURegs *R, uint8_t Stub[TEENSY_CPU_STUB_LEN],
                                                                   uint8_t Frame[3], uint16_t *FrameAt,
                                                                   uint8_t Tail[TEENSY_CPU_TAIL_LEN], uint16_t *TailAt)
{
   if (R->S < 3 + TEENSY_CPU_TAIL_LEN) return false;
   *FrameAt = (uint16_t)(0x100 + R->S - 2);
   Frame[0] = (uint8_t)((R->P & ~0x10) | 0x20);
   Frame[1] = (uint8_t)R->PC;
   Frame[2] = (uint8_t)(R->PC >> 8);
   *TailAt = (uint16_t)(0x100 + R->S - 3 - TEENSY_CPU_TAIL_LEN);
   const uint8_t T[TEENSY_CPU_TAIL_LEN] = { 0x85, 0x01, 0xa9, R->A, 0x40 };   // STA $01 / LDA #A / RTI
   memcpy(Tail, T, sizeof T);
   const uint8_t Code[] = {
      0xee, TEENSY_CPU_STUB_COUNT & 0xff, TEENSY_CPU_STUB_COUNT >> 8,      // INC $1FFC
      0x4c, (TEENSY_CPU_STUB_AT + 3) & 0xff, TEENSY_CPU_STUB_AT >> 8,      // JMP $DF53, until the operand is $DF56
      0xa9, R->Ddr, 0x85, 0x00,                                           // LDA #DDR / STA $00
      0xa2, (uint8_t)(R->S - 3), 0x9a,                                    // LDX #S-3 / TXS
      0xa2, R->X, 0xa0, R->Y,                                             // LDX #X / LDY #Y
      0xa9, R->Port,                                                      // LDA #PORT
      0x4c, (uint8_t)*TailAt, (uint8_t)(*TailAt >> 8),                    // JMP tail
   };
   memset(Stub, 0xea, TEENSY_CPU_STUB_LEN);
   memcpy(Stub, Code, sizeof Code);
   return true;
}

#endif
