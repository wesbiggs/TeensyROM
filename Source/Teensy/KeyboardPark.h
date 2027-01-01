// SPDX-License-Identifier: MIT

// The 6502 code that takes the running program off the CPU for the keyboard grab (KeyboardGrab.h), and
// puts it back.  A CPU held by /DMA leaves the address bus to float in every Phi2 high, and on a C128 and
// some C64s that rewrites cells of whole DRAM rows within milliseconds, so the CPU has to keep running.
// tests/keyboard_grab_harness.cpp runs this code on a 6502.
//
// In:  one DMA transfer saves and replaces the bytes in KeyParkSpans, and asserts /NMI before it lets
//      the CPU go.  The NMI goes to the entry code, which banks I/O in, switches a C128 to 1 MHz, writes
//      KeyPark_Arrived and stays in a JMP to itself in RAM, reading nothing else.  /NMI stays low, so
//      neither RESTORE nor CIA 2 can interrupt it.
// Out: a DMA write changes the JMP's low operand byte, the one byte a write can change safely under a
//      running CPU, and the next JMP goes to KeyPark_Spin in IO2, which the TR serves from KeyPark.  The CPU
//      stays there while the saved bytes go back, then builds the last few instructions (Tail) below the
//      program's stack and runs them there, since $01 or the MMU may bank IO2 out again.  They read $DD0D
//      just after /NMI goes up: a CIA 2 interrupt that came due before would hold the line low for good, and
//      one that comes due from then on has its edge.
//
// The DMA can halt the CPU in the middle of an NMI of the program's own, between the two bytes of the vector:
// it halts on the read after a write, and the vector is read right after three pushes.  So the entry code's
// address has the low byte of the vector it replaces, and either half read before the change is still right.
//
// The program needs 34 bytes of stack below it, less than 4 of them for longer than a few cycles.
#ifndef KEYBOARD_PARK_H
#define KEYBOARD_PARK_H

#include <stdint.h>
#include <string.h>

enum KeyParkWays : uint8_t
{
   KeyParkC64,        // C64: from the KERNAL's NMI entry through $0318, or from the RAM vector with it banked out.  The
                      // latter also for KeyParkC128Own if a DMA can't see the MMU: I/O is in then, and $01 comes back too
   KeyParkC128Kernal, // C128 mode: the KERNAL's $FF05 has saved the registers and the MMU's $FF00 before ($0318)
   KeyParkC128Own,    // C128 mode: a program with an NMI vector of its own in RAM
   KeyParkWaysNum
};

enum : uint16_t
{
   KeyPark_LowPage   = 0x0300,  // the entry code, in RAM no banking takes away
   KeyPark_LowerPage = 0x0200,  // where it would overlap $0318, or leave a C128's 1 KB of common RAM
   KeyPark_HighPage  = 0xFD00,  // for a vector in RAM near that, so in the bank the CPU sees; below the MMU's $FF00
   KeyPark_IO2    = 0x80,    // KeyPark's place in IO2
};

enum : uint8_t  // offsets in KeyPark
{
   KeyPark_Arrived = 0,     // written by the entry code
   KeyPark_Left    = 1,     // written by Tail: /NMI goes up in this cycle
   KeyPark_Spin    = 2,     // JMP to itself, until its low operand byte is KeyPark_GoOn's address
   KeyPark_GoOn    = 5,
   KeyPark_Len     = 0x60,
   KeyPark_Pad     = 10,    // stack left free under the program for an NMI once /NMI is up
};

// The entry code for Way, at most 40 bytes, and where its last JMP is.  Low is the replaced vector's low byte, High that
// it was the one at $FFFA.
static FLASHMEM uint8_t KeyParkEntry(KeyParkWays Way, bool High, uint8_t Low, uint8_t *Code, uint16_t &At, uint16_t &LoopAt)
{
   static const uint8_t C64[] PROGMEM = {
      0x48,                          // PHA
      0xA5, 0x01, 0x48,              // LDA $01, PHA
      0xA5, 0x00, 0x48,              // LDA $00, PHA
      0xA9, 0x2F, 0x85, 0x00,        // $00 as the KERNAL has it, so $01's low bits reach the PLA
      0xA5, 0x01, 0x09, 0x05, 0x85, 0x01 };  // I/O in, the KERNAL as it is: an NMI on the way out needs the program's vector
   static const uint8_t C128Own[] PROGMEM = {
      0x48,                          // PHA
      0xAD, 0x00, 0xFF, 0x48,        // LDA $FF00, PHA
      0x29, 0xFE, 0x8D, 0x00, 0xFF };        // I/O in, the RAM bank as it is
   static const uint8_t Slow[] PROGMEM = {
      0xAD, 0x30, 0xD0, 0x48,        // LDA $D030, PHA: $FF on a C64, which has no such register
      0x29, 0xFE, 0x8D, 0x30, 0xD0,  // 1 MHz
      0x8D, KeyPark_IO2 + KeyPark_Arrived, 0xDF };
   if (High) At = KeyPark_HighPage;
   else At = Low < 0x1A || (Way == KeyParkC128Kernal && Low > 0xEB) ? KeyPark_LowerPage : KeyPark_LowPage;
   At |= Low;
   uint8_t Len = 0;
   if (Way == KeyParkC64) { memcpy(Code, C64, sizeof C64); Len = sizeof C64; }
   else if (Way == KeyParkC128Own) { memcpy(Code, C128Own, sizeof C128Own); Len = sizeof C128Own; }
   memcpy(Code + Len, Slow, sizeof Slow);
   Len += sizeof Slow;
   while ((uint8_t)(At + Len) > 0xFC) Code[Len++] = 0xEA;   // both JMPs in one page: only the low byte gets changed
   LoopAt = At + Len;
   const uint8_t Loop[] = { 0x4C, (uint8_t)LoopAt, (uint8_t)(LoopAt >> 8),
                            0x4C, KeyPark_IO2 + KeyPark_Spin, 0xDF };  // where the first JMP goes in the end
   memcpy(Code + Len, Loop, sizeof Loop);
   return Len + sizeof Loop;
}

// What IO2 serves for Way.  The code stores into its own operands and into Tail.
static FLASHMEM void KeyParkExit(KeyParkWays Way, uint8_t *Park)
{
   uint8_t Tail[24], TailLen = 0, SAt, XAt = 0, AAt = 0, BankAt = 0;
   const auto T = [&](uint8_t Byte) __attribute__((always_inline)) { Tail[TailLen++] = Byte; };
   T(0x8D); T(0x30); T(0xD0);                          // STA $D030
   T(0x8D); T(KeyPark_IO2 + KeyPark_Left); T(0xDF);    // STA: /NMI up
   T(0xAD); T(0x0D); T(0xDD);                          // LDA $DD0D
   if (Way == KeyParkC64) { T(0xA9); BankAt = TailLen; T(0); T(0x85); T(0x01); }                // LDA #, STA $01
   if (Way == KeyParkC128Own) { T(0xA9); BankAt = TailLen; T(0); T(0x8D); T(0x00); T(0xFF); }   // LDA #, STA $FF00
   T(0xA2); SAt = TailLen; T(0); T(0x9A);              // LDX #, TXS
   if (Way == KeyParkC128Kernal) { T(0x4C); T(0x33); T(0xFF); }   // its end of an interrupt: $FF00, Y, X, A, RTI
   else { T(0xA2); XAt = TailLen; T(0); T(0xA9); AAt = TailLen; T(0); T(0x40); }                // LDX #, LDA #, RTI

   memset(Park, 0xEA, KeyPark_Len);
   const uint8_t TailAt = KeyPark_Len - TailLen;
   memcpy(Park + TailAt, Tail, TailLen);
   uint8_t Len = KeyPark_Spin, SpeedAt[2], DdrAt[2], JmpAt[2];
   const auto P = [&](uint8_t Byte) __attribute__((always_inline)) { Park[Len++] = Byte; };
   const auto Keep = [&](uint8_t Op, uint8_t To) __attribute__((always_inline))   // Op To in KeyPark; returns where To is
      { P(Op); P(KeyPark_IO2 + To); P(0xDF); return (uint8_t)(Len - 2); };
   P(0x4C); P(KeyPark_IO2 + KeyPark_Spin); P(0xDF);
   P(0xD8);                                                             // CLD
   if (XAt) Keep(0x8E, TailAt + XAt);                                   // STX
   P(0x68); SpeedAt[0] = Keep(0x8D, 0);                                 // PLA, STA
   if (Way == KeyParkC64) { P(0x68); DdrAt[0] = Keep(0x8D, 0); }
   if (BankAt) { P(0x68); Keep(0x8D, TailAt + BankAt); }
   if (AAt) { P(0x68); Keep(0x8D, TailAt + AAt); }
   P(0xBA); Keep(0x8E, TailAt + SAt);                                   // TSX, STX: S as the program's NMI left it
   P(0x8A); P(0x38); P(0xE9); P(KeyPark_Pad); P(0xAA); P(0x9A);         // TXA, SEC, SBC #, TAX, TXS
   P(0xA2); P(TailLen - 1);                                             // LDX #
   Keep(0xBD, TailAt); P(0x48); P(0xCA); P(0x10); P(0xF9);              // LDA Tail,X, PHA, DEX, BPL
   P(0xBA); P(0xE8); JmpAt[0] = Keep(0x8E, 0);                          // TSX, INX, STX
   if (Way == KeyParkC64) { P(0xA9); DdrAt[1] = Len; P(0); P(0x85); P(0x00); }   // LDA #, STA $00
   P(0xA9); SpeedAt[1] = Len; P(0);                                     // LDA #
   P(0x4C); JmpAt[1] = Len; P(0); P(0x01);                              // JMP Tail's copy
   Park[SpeedAt[0]] = KeyPark_IO2 + SpeedAt[1];
   Park[JmpAt[0]] = KeyPark_IO2 + JmpAt[1];
   if (Way == KeyParkC64) Park[DdrAt[0]] = KeyPark_IO2 + DdrAt[1];
}

#endif
