; SPDX-License-Identifier: MIT
;
; Shared code for the light pen games: the pen read, the cursor sprite, sound, random numbers
;  and screen text. Included by each game after its BASIC stub.
;
; The pen read is the plain one any light pen program uses, so it works with a real pen as well
;  as with the TR+ USB Mouse Light Pen: once a frame, after the VIC's raster flag says the frame's
;  visible part has passed, check the light pen flag ($D019 bit 3) and, when it is set, read
;  $D013/$D014 and acknowledge it. The pen counts as down while it latches; it counts as lifted
;  after 3 frames in a row with no latch, so a missed frame doesn't drop a drag.
;
; The frame wait polls the raster flag for line $FB, not $D012 itself: while the TR+ holds the
;  bus to strike, the CPU doesn't see the lines go by, and a compare on $D012 can miss its line.
;
; With the TR+ handler there ("TRL" at $DE04), $DE00/$DE01 say where the mouse aims while the
;  button is up, so the cursor can follow the mouse before it presses.

VIC_SprX0   = $d000
VIC_SprY0   = $d001
VIC_SprXMSB = $d010
VIC_Ctrl1   = $d011
VIC_Raster  = $d012
VIC_LPX     = $d013
VIC_LPY     = $d014
VIC_SprEn   = $d015
VIC_SprExpY = $d017
VIC_MemPtr  = $d018
VIC_IRQFlag = $d019
VIC_SprPri  = $d01b
VIC_SprMC   = $d01c
VIC_SprExpX = $d01d
VIC_Border  = $d020
VIC_Backgnd = $d021
VIC_SprCol0 = $d027
IRQ_LP      = $08
IRQ_Raster  = $01

SID         = $d400
SID_Volume  = $d418

TR_AimX     = $de00
TR_AimY     = $de01
TR_ID       = $de04
TR_Status   = $de02
TR_Dither   = $08             ; TR_Status bit: write it to turn dithering on, 0 to turn it off

Screen      = $0400
ColorRAM    = $d800
SprPtrs     = Screen+$3f8
CursorSpr   = 7
CursorCX    = 11              ; the crosshair's middle pixel within its sprite
CursorCY    = 10

zp_ptr      = $10             ; 16-bit pointers and scratch, in BASIC's zero page (we never
zp_ptr2     = $12             ;  return to BASIC)
zp_ip       = $14
zp_a16      = $16
zp_b16      = $18
zp_t0       = $1a
zp_t1       = $1b
zp_t2       = $1c
zp_t3       = $1d

; ---- light pen ----

!zone PenInit
PenInit
   lda #0
   sta PenDown
   sta PenPressed
   sta PenReleased
   sta HaveTR
   lda #3
   sta PenUpFrames
   lda TR_ID                     ; the TR serves "TRL" in ASCII
   cmp #$54
   bne +
   lda TR_ID+1
   cmp #$52
   bne +
   lda TR_ID+2
   cmp #$4c
   bne +
   inc HaveTR
+  lda #$fb                      ; the raster flag, not an interrupt, at the bottom border
   sta VIC_Raster
   lda VIC_Ctrl1
   and #$7f
   sta VIC_Ctrl1
   lda #IRQ_LP | IRQ_Raster
   sta VIC_IRQFlag               ; drop a latch from before we started
   rts

; A = TR_Dither or 0: turns the TR's dithering on or off, if the TR is there
SetTRDither
   ldx HaveTR
   beq +
   sta TR_Status
+  rts

; Once a frame: waits for the bottom border, reads the pen, plays sound, moves the cursor.
;  After it: PenDown, PenPressed (went down this frame), PenReleased (lifted this frame),
;  PenLX/PenLY (the last latch, kept after the pen lifts), PenSX (16-bit)/PenSY in sprite
;  coordinates.
!zone Frame
Frame
-  lda VIC_IRQFlag
   and #IRQ_Raster
   beq -
   lda #IRQ_Raster
   sta VIC_IRQFlag
   inc FrameCount
   jsr Rand                      ; stir the generator once a frame
   lda #0
   sta PenPressed
   sta PenReleased
   lda VIC_IRQFlag
   and #IRQ_LP
   beq .nohit
   lda VIC_LPX
   sta PenLX
   lda VIC_LPY
   sta PenLY
   lda #IRQ_LP
   sta VIC_IRQFlag
   lda #0
   sta PenUpFrames
   lda PenDown
   bne .conv
   lda #1
   sta PenDown
   sta PenPressed
   bne .conv
.nohit
   lda PenDown
   beq .conv
   inc PenUpFrames
   lda PenUpFrames
   cmp #3
   bcc .conv
   lda #0
   sta PenDown
   lda #1
   sta PenReleased
.conv
   lda PenLX
   jsr LatchToSprX
   sta PenSX
   stx PenSX+1
   lda PenLY
   sta PenSY
   jsr SndTick
   jmp UpdateCursor

; A = a $D013 value. Returns the sprite X of the beam (twice it) in A (low) and X (high).
;  Values from $E0 up are the left border past the wrap, so they come back as 0.
LatchToSprX
   cmp #$e0
   bcc +
   lda #0
+  ldx #0
   asl
   bcc +
   inx
+  rts

!zone UpdateCursor
UpdateCursor
   lda PenDown
   beq .up
   lda PenSX
   sta zp_a16
   lda PenSX+1
   sta zp_a16+1
   ldy PenSY
   lda CursorDownCol
   jmp .show
.up
   lda HaveTR
   beq .hide
   lda TR_AimX
   jsr LatchToSprX
   sta zp_a16
   stx zp_a16+1
   ldy TR_AimY
   lda CursorUpCol
.show
   sta VIC_SprCol0+CursorSpr
   sec                           ; centre the crosshair on the point
   lda zp_a16
   sbc #CursorCX
   sta zp_a16
   lda zp_a16+1
   sbc #0
   sta zp_a16+1
   tya
   sec
   sbc #CursorCY
   ldx #CursorSpr
   jsr SetSprPos
   lda VIC_SprEn
   ora #1 << CursorSpr
   sta VIC_SprEn
   rts
.hide
   lda VIC_SprEn
   and #$ff - (1 << CursorSpr)
   sta VIC_SprEn
   rts

; ---- sprites ----

; Sprite X (0-7) to sprite X coordinate zp_a16 (16-bit) and Y coordinate A. An X past the right
;  edge or below 0 parks the sprite at 0, off the left of the screen.
!zone SetSprPos
SetSprPos
   pha
   txa
   asl
   tay
   pla
   sta VIC_SprY0,y
   lda zp_a16+1
   cmp #2
   bcc +
   lda #0
   sta zp_a16
   sta zp_a16+1
+  lda zp_a16
   sta VIC_SprX0,y
   lda SprBit,x
   ldy zp_a16+1
   beq +
   ora VIC_SprXMSB
   sta VIC_SprXMSB
   rts
+  eor #$ff
   and VIC_SprXMSB
   sta VIC_SprXMSB
   rts

SprBit     !byte 1, 2, 4, 8, 16, 32, 64, 128

; ---- random numbers: a 16-bit Galois LFSR ----

!zone Rand
RandSeed
   lda $dc04
   eor VIC_Raster
   sta RndLo
   lda $dc05
   eor FrameCount
   ora #1
   sta RndHi
   rts

Rand
   lsr RndHi
   ror RndLo
   bcc +
   lda RndHi
   eor #$b4
   sta RndHi
+  lda RndLo
   eor RndHi
   rts

; A random number from 0 to A-1 (A from 1 to 128)
RandMod
   sta zp_t3
   jsr Rand
   and #$7f
-  cmp zp_t3
   bcc +
   sbc zp_t3
   bcs -
+  rts

; ---- sound: voice 1, one note at a time, with an optional sweep ----

!zone Sound
SndInit
   ldx #$18
   lda #0
-  sta SID,x
   dex
   bpl -
   lda #$08
   sta SID+3                     ; pulse width 50%
   lda #$0f
   sta SID_Volume
   rts

; A = frequency high byte, X = waveform ($11 triangle, $21 saw, $41 pulse, $81 noise),
;  Y = frames to hold the gate. SndSweep (signed) is added to the frequency each frame; it is
;  reset to 0 here, so set it after the call.
SndPlay
   sta SndFreq
   sta SID+1
   lda #0
   sta SID
   sta SndSweep
   lda #$09                      ; attack 0, decay 9
   sta SID+5
   lda #$a6                      ; sustain 10, release 6
   sta SID+6
   txa
   and #$fe
   sta SID+4                     ; gate off first, so a new note restarts the envelope
   sta SndWave
   txa
   sta SID+4
   sty SndTimer
   rts

SndTick
   lda SndTimer
   beq +
   dec SndTimer
   bne ++
   lda SndWave
   sta SID+4
   rts
++ lda SndFreq
   clc
   adc SndSweep
   sta SndFreq
   sta SID+1
+  rts

; ---- screen ----

; Fills the screen with A and its colors with X
!zone ClearScreen
ClearScreen
   ldy #0
-  sta Screen,y
   sta Screen+$100,y
   sta Screen+$200,y
   sta Screen+$2e8,y
   iny
   bne -
   txa
-  sta ColorRAM,y
   sta ColorRAM+$100,y
   sta ColorRAM+$200,y
   sta ColorRAM+$2e8,y
   iny
   bne -
   rts

; jsr PrintAt / !word <screen address> / !scr "text", 0
!zone PrintAt
PrintAt
   pla
   sta zp_ip
   pla
   sta zp_ip+1
   ldy #1
   lda (zp_ip),y
   sta zp_ptr
   iny
   lda (zp_ip),y
   sta zp_ptr+1
   clc
   lda zp_ip
   adc #3
   sta zp_ip
   bcc +
   inc zp_ip+1
+  ldy #0
-  lda (zp_ip),y
   beq +
   sta (zp_ptr),y
   iny
   bne -
+  tya                           ; return past the 0: rts adds the last 1
   clc
   adc zp_ip
   tax
   lda zp_ip+1
   adc #0
   pha
   txa
   pha
   rts

; A (0-99) as two digits at (zp_ptr)
!zone Print2Dec
Print2Dec
   ldx #$30
-  cmp #10
   bcc +
   sbc #10
   inx
   bne -
+  ora #$30
   ldy #1
   sta (zp_ptr),y
   txa
   dey
   sta (zp_ptr),y
   rts

; Score, 3 bytes of BCD with the high byte first, as 6 digits at (zp_ptr)
!zone PrintScore
PrintScore
   ldx #0
   ldy #0
-  lda Score,x
   lsr
   lsr
   lsr
   lsr
   ora #$30
   sta (zp_ptr),y
   iny
   lda Score,x
   and #$0f
   ora #$30
   sta (zp_ptr),y
   iny
   inx
   cpx #3
   bne -
   rts

; Adds A (BCD, 0-99) to the 3-byte BCD Score
AddScore
   sed
   clc
   adc Score+2
   sta Score+2
   lda Score+1
   adc #0
   sta Score+1
   lda Score
   adc #0
   sta Score
   cld
   rts

; Waits A frames
WaitFrames
   sta WaitCount
-  jsr Frame
   dec WaitCount
   bne -
   rts

; ---- shared state ----

PenDown       !byte 0
PenPressed    !byte 0
PenReleased   !byte 0
PenUpFrames   !byte 3
PenLX         !byte 0
PenLY         !byte 0
PenSX         !word 0
PenSY         !byte 0
HaveTR        !byte 0
CursorUpCol   !byte 7
CursorDownCol !byte 1
FrameCount    !byte 0
WaitCount     !byte 0
RndLo         !byte $5a
RndHi         !byte $c3
SndTimer      !byte 0
SndWave       !byte 0
SndFreq       !byte 0
SndSweep      !byte 0
Score         !byte 0, 0, 0

CrossSprite                      ; 24x21, centre at (11, 10)
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %11111110, %00000000, %11111110
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
   !byte %00000000, %00010000, %00000000
