// SPDX-License-Identifier: MIT
#pragma once

// The USB Light Pen's pointer sprite (IOH_LightPen.c, LightPen_FlagPointer), drawn by the TR by DMA
//  while a mouse is plugged in, so the pen can be steered before it is pressed.
//
// It takes a sprite the program has switched off in $D015: the last one free, as sprite 7 is the one
//  programs reach for last; with all eight on it draws nothing.  The shape goes in the tape buffer at
//  $0340 (sprite block 13), so it shows only while the VIC uses bank 0 ($DD00 bits 0-1 both set), as
//  BASIC and most text programs leave it; in any other bank it stays off.  Each update reads back the
//  sprite's position and shape pointer: if the program has changed either, it has taken the sprite,
//  so the TR leaves it as it is and looks for another.  A program that switches the sprite off
//  without taking it (a write to $D015 without its bit) gets it back on at the next update.
//
// Written against a Bus with Cycle(Addr, Read, Data), one C64 bus cycle that returns false when it
//  could not be used, so the host harness (tests/light_pen_pointer_harness.cpp) runs the same code.

#include <stdint.h>

#define LightPen_PtrBlock      13     // $0340, the tape buffer
#define LightPen_PtrColour     1      // white
#define LightPen_PtrNone       0xff
#define LightPen_PtrShapeEvery 50     // updates between rewrites of the shape and its settings

static const uint8_t LightPen_PtrShape[63] = {  // an arrow, its tip at the top left: the aim
   0x80,0,0, 0xc0,0,0, 0xe0,0,0, 0xf0,0,0, 0xf8,0,0, 0xfc,0,0, 0xfe,0,0, 0xff,0,0, 0xf8,0,0,
   0xd8,0,0, 0x8c,0,0, 0x0c,0,0, 0x06,0,0, 0x06,0,0, 0,0,0, 0,0,0, 0,0,0, 0,0,0, 0,0,0,
   0,0,0, 0,0,0 };

struct LightPenPointer
{
   volatile bool     Wanted = false;     // thread: a pointer should show
   volatile uint16_t X = 0;              // thread: where, in sprite coordinates (its tip)
   volatile uint8_t  Y = 0;
   volatile bool     Dirty = false;      // thread: moved, or Wanted changed, since the last update
   volatile uint8_t  Sprite = LightPen_PtrNone;  // update: the sprite it holds
   uint16_t LastX = 0;                   // update: what it last wrote there
   uint8_t  LastY = 0, LastPtr = 0;
   uint16_t Screen = 0;                  // update: the screen whose pointer bytes it wrote
   uint8_t  Updates = 0;
};

template <typename Bus> static inline uint8_t LightPenPtr_Read(Bus &B, uint16_t Addr)
{
   uint8_t Data = 0;
   while (!B.Cycle(Addr, true, Data));
   return Data;
}

template <typename Bus> static inline void LightPenPtr_Write(Bus &B, uint16_t Addr, uint8_t Data)
{
   while (!B.Cycle(Addr, false, Data));
}

template <typename Bus> static inline void LightPenPtr_ClearBit(Bus &B, uint16_t Addr, uint8_t Bit)
{
   const uint8_t V = LightPenPtr_Read(B, Addr);
   if (V & Bit) LightPenPtr_Write(B, Addr, V & ~Bit);
}

// Whether the sprite it holds is still as it left it: its position, and its shape pointer while the
//  screen is where it was
template <typename Bus> static inline bool LightPenPtr_StillOurs(Bus &B, const LightPenPointer &P, uint8_t S, uint16_t Screen)
{
   const uint16_t X = LightPenPtr_Read(B, 0xd000 + S * 2) | ((LightPenPtr_Read(B, 0xd010) >> S & 1) << 8);
   if (X != P.LastX || LightPenPtr_Read(B, 0xd001 + S * 2) != P.LastY) return false;
   return Screen != P.Screen || LightPenPtr_Read(B, Screen + 0x3f8 + S) == P.LastPtr;
}

// One update, with the bus held: show, move or hide the pointer
template <typename Bus> static inline void LightPen_PtrUpdate(Bus &B, LightPenPointer &P)
{
   P.Dirty = false;
   uint8_t S = P.Sprite;
   const bool Bank0 = (LightPenPtr_Read(B, 0xdd00) & 3) == 3;
   const uint16_t Screen = (uint16_t)((LightPenPtr_Read(B, 0xd018) >> 4) * 0x400);
   if (S != LightPen_PtrNone && !LightPenPtr_StillOurs(B, P, S, Screen)) S = LightPen_PtrNone;  // the program took it
   if (!P.Wanted || !Bank0)
   {  // off: its sprite goes off; one the program took is the program's
      if (S != LightPen_PtrNone) LightPenPtr_ClearBit(B, 0xd015, 1 << S);
      P.Sprite = LightPen_PtrNone;
      return;
   }
   const uint8_t Enabled = LightPenPtr_Read(B, 0xd015);
   bool Fresh = false;
   if (S == LightPen_PtrNone)
   {  // the last sprite the program has off
      for (int8_t i = 7; i >= 0 && S == LightPen_PtrNone; i--) if (!(Enabled >> i & 1)) S = (uint8_t)i;
      if (S == LightPen_PtrNone) { P.Sprite = S; return; }  // all in use: none
      Fresh = true;
   }
   const uint8_t Bit = 1 << S;
   if (Fresh || ++P.Updates >= LightPen_PtrShapeEvery)
   {
      P.Updates = 0;
      for (uint8_t i = 0; i < sizeof LightPen_PtrShape; i++) LightPenPtr_Write(B, LightPen_PtrBlock * 64 + i, LightPen_PtrShape[i]);
      LightPenPtr_ClearBit(B, 0xd017, Bit);  // not stretched
      LightPenPtr_ClearBit(B, 0xd01d, Bit);
      LightPenPtr_ClearBit(B, 0xd01c, Bit);  // one colour
      LightPenPtr_ClearBit(B, 0xd01b, Bit);  // in front of the picture
      LightPenPtr_Write(B, 0xd027 + S, LightPen_PtrColour);
   }
   P.Screen = Screen;
   P.LastPtr = LightPen_PtrBlock;
   LightPenPtr_Write(B, Screen + 0x3f8 + S, LightPen_PtrBlock);
   const uint16_t X = P.X;
   const uint8_t Y = P.Y;
   LightPenPtr_Write(B, 0xd000 + S * 2, (uint8_t)X);
   const uint8_t Msb = LightPenPtr_Read(B, 0xd010);
   const uint8_t NewMsb = (X & 0x100) ? (Msb | Bit) : (Msb & ~Bit);
   if (NewMsb != Msb) LightPenPtr_Write(B, 0xd010, NewMsb);
   LightPenPtr_Write(B, 0xd001 + S * 2, Y);
   P.LastX = X & 0x1ff;
   P.LastY = Y;
   if (!(Enabled & Bit)) LightPenPtr_Write(B, 0xd015, Enabled | Bit);
   P.Sprite = S;
}
