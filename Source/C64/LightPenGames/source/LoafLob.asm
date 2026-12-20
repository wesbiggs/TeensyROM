; SPDX-License-Identifier: MIT
;
; Loaf Lob: a catapult game for the light pen, to show off the TeensyROM+ USB Mouse Light Pen
;  (and any real light pen).
;
; Press on the loaf in the sling, pull it back and let go: it flies the opposite way, harder the
;  further you pulled, and the dots show where it will go. Land it in the bin from the top. Six
;  bins, from an easy wide one to one behind a tall wall; the score is how many loaves it took.
;
; The pen counts as let go after 3 frames with no latch, and the shot uses the pull as it was at
;  the last latch, so a release doesn't fling the loaf from wherever the pen ends up. The pull is
;  clamped to 40 pixels each way; the launch speed is 2.5 times the pull, in sixteenths of a pixel
;  a frame, so a full pull leaves at 6.25 pixels a frame.
;
; The pull's X is the mean of the last 8 latches. On a TR+ the game turns the TR's dithering on,
;  which makes those 8 average to the mouse's aim to 2 pixels instead of the 8-pixel steps of a
;  single strike; with a real pen the mean smooths its jitter.
;
; Positions are in sprite coordinates (the text area is X 24-343, Y 50-249), kept in sixteenths
;  of a pixel for the flight.

   !convtab scr

   * = $0801
   !word BasicEnd, 2026
   !byte $9e
   !byte (Start/1000)+$30, ((Start/100)%10)+$30, ((Start/10)%10)+$30, (Start%10)+$30
   !byte 0
BasicEnd
   !word 0

   !src "source/Common.asm"

!macro cmp16m .a, .b {           ; carry set if .a >= .b, unsigned
   lda .a
   cmp .b
   lda .a+1
   sbc .b+1
}

SprData     = $3000
SprCursor   = SprData
SprLoaf     = SprData+$40
SprBin      = SprData+$80
SprDot      = SprData+$c0
BinSpr      = 0               ; the bin is sprite 0 so it sits in front of the loaf
LoafSpr     = 1
DotSpr0     = 2               ; sprites 2-6 are the aiming dots
NumDots     = 5
DotStep     = 6               ; frames of flight between dots
NumLevels   = 6

AnchorX     = 68              ; the loaf's centre at rest in the sling
AnchorY     = 178
GrabR       = 24              ; how near the loaf a press must be to grab it
MaxPull     = 40
MinPull     = 6               ; a pull shorter than this each way puts the loaf back
Gravity     = 3               ; sixteenths of a pixel a frame, each frame
GroundY     = 226             ; top of the grass (row 22)
LoafHalfH   = 5
Block       = $a0             ; reversed space: a solid character cell

SkyCol      = 14
TextCol     = 0

Start
   lda #SkyCol
   sta VIC_Border
   sta VIC_Backgnd
   lda #0
   sta VIC_SprEn
   sta VIC_SprExpY
   sta VIC_SprMC
   sta VIC_SprPri
   lda #$15                      ; screen $0400, the ROM's upper case characters
   sta VIC_MemPtr
   ldx #63
-  lda CrossSprite,x
   sta SprCursor,x
   lda LoafSprite,x
   sta SprLoaf,x
   lda BinSprite,x
   sta SprBin,x
   lda DotSprite,x
   sta SprDot,x
   dex
   bpl -
   lda #SprCursor/64
   sta SprPtrs+CursorSpr
   lda #SprLoaf/64
   sta SprPtrs+LoafSpr
   lda #SprBin/64
   sta SprPtrs+BinSpr
   ldx #NumDots-1
-  lda #SprDot/64
   sta SprPtrs+DotSpr0,x
   lda #1
   sta VIC_SprCol0+DotSpr0,x
   dex
   bpl -
   lda #8                        ; orange loaf, dark grey bin
   sta VIC_SprCol0+LoafSpr
   lda #11
   sta VIC_SprCol0+BinSpr
   lda #0
   sta CursorUpCol
   lda #1
   sta CursorDownCol
   jsr SndInit
   jsr PenInit
   jsr RandSeed
   lda #TR_Dither
   jsr SetTRDither

NewGame
   lda #0
   sta Level
   sta Throws

NewLevel
   jsr SetupLevel
   jsr DrawLevel
   jsr ResetLoaf

; ---- once a frame ----
!zone Main
Main
   jsr Frame
   lda State
   cmp #StPull
   bne +
   jmp Pulling
+  cmp #StFly
   bne +
   jmp Flying
+
; ready: waiting for a press on the loaf
   lda PenPressed
   beq Main
   jsr PenFromAnchor
   lda #GrabR
   jsr Within
   bcc .notloaf
   lda #StPull
   sta State
   ldx #7                        ; start the X mean at the grab
   lda PenLX
   jsr UnwrapLX
-  sta Ring,x
   dex
   bpl -
   lda #$30
   ldx #$11
   ldy #2
   jsr SndPlay
   jsr Hint
   !scr "pull back, then let go", 0
   jmp Main
.notloaf
   jsr Hint
   !scr "press on the loaf to grab it", 0
   jmp Main

!zone Pulling
Pulling
   lda PenReleased
   bne .letgo
   lda PenDown
   bne +
   jmp Main
+  lda PenUpFrames               ; a latch this frame: into the mean
   bne +
   lda RingIdx
   and #7
   tax
   lda PenLX
   jsr UnwrapLX
   sta Ring,x
   inc RingIdx
+  jsr PenFromAnchor
   jsr MeanX
   jsr ClampPull
   jsr PullToLoaf
   jsr DrawLoaf
   jsr DrawDots
   jmp Main
.letgo
   lda PullX                     ; a short pull puts it back
   jsr Abs8
   cmp #MinPull
   bcs .launch
   lda PullY
   jsr Abs8
   cmp #MinPull
   bcs .launch
   jsr ResetLoaf
   jmp Main
.launch
   jsr HideDots
   lda Throws
   cmp #99
   bcs +
   inc Throws
+
   jsr DrawStatus
   lda #StFly
   sta State
   lda #$28
   ldx #$81
   ldy #14
   jsr SndPlay
   lda #$fe
   sta SndSweep
   jsr Hint
   !scr "", 0
   jmp Main

!zone Flying
Flying
   lda LX
   sta PrevX
   lda LX+1
   sta PrevX+1
   lda PY
   sta PrevPY
   lda PY+1
   sta PrevPY+1
   jsr Step
   jsr ToPixels
   ; off the left or right edge
   lda PX+1
   bmi .miss
   lda PX
   cmp #<360
   lda PX+1
   sbc #>360
   bcs .miss
   ; above the top of the screen: nothing to hit up there
   lda PY+1
   beq +
   jmp .draw
+  lda PY
   cmp #GroundY-LoafHalfH
   bcs .miss
   ; into the bin from the top
   lda VY+1
   bmi .bin
   lda PrevPY+1
   bne .bin
   lda PrevPY
   cmp BinTop
   bcs .bin
   lda PY
   cmp BinTop
   bcc .bin
   +cmp16m PX, SuccL
   bcc .bin
   +cmp16m SuccR, PX
   bcc .bin
   jmp Scored
.miss
   jmp Missed
.bin                             ; hit the bin's side or rim: bounce back
   lda PY
   cmp BinTop
   bcc .wall
   +cmp16m PX, BoxL
   bcc .wall
   +cmp16m BoxR, PX
   bcc .wall
   jsr Bounce
   jmp .draw
.wall
   lda WallOn
   beq .draw
   lda PY
   cmp WallTop
   bcc .draw
   +cmp16m PX, WallL
   bcc .draw
   +cmp16m WallR, PX
   bcc .draw
   lda PrevPY+1                  ; came down onto the top: it stops there
   bne .miss
   lda PrevPY
   cmp WallTop
   bcc .miss
.bounce
   jsr Bounce
.draw
   jsr DrawLoaf
   jmp Main

Scored
   lda BinTop                    ; drop it inside, behind the bin's front
   clc
   adc #8
   sta PY
   lda #0
   sta PY+1
   ldy Level
   lda LvBinW,y
   lsr
   clc
   adc BinX
   sta PX
   lda BinX+1
   adc #0
   sta PX+1
   jsr DrawLoafPx
   jsr Hint
   !scr "in the bin!", 0
   ldx #0
-  stx Note
   lda Jingle,x
   ldx #$11
   ldy #6
   jsr SndPlay
   lda #8
   jsr WaitFrames
   ldx Note
   inx
   cpx #4
   bne -
   lda #60
   jsr WaitFrames
   inc Level
   lda Level
   cmp #NumLevels
   beq Finished
   jmp NewLevel

Missed
   jsr Hint
   !scr "missed! have another go", 0
   lda #$10
   ldx #$21
   ldy #16
   jsr SndPlay
   lda #$ff
   sta SndSweep
   lda #50
   jsr WaitFrames
   jsr ResetLoaf
   jmp Main

Finished
   lda #StDone
   sta State
   jsr Hint
   !scr "all six bins fed!", 0
   jsr PrintAt
   !word Screen+40*4+4
   !scr "loaves thrown:", 0
   lda #<(Screen+40*4+19)
   sta zp_ptr
   lda #>(Screen+40*4+19)
   sta zp_ptr+1
   lda Throws
   jsr Print2Dec
   jsr PrintAt
   !word Screen+40*6+4
   !scr "par is 6. tap to play again.", 0
   lda #50
   jsr WaitFrames
-  jsr Frame
   lda PenPressed
   beq -
   jmp NewGame

; ---- flight ----

; One frame of flight: gravity, then move
Step
   clc
   lda VY
   adc #Gravity
   sta VY
   bcc +
   inc VY+1
+  clc
   lda LX
   adc VX
   sta LX
   lda LX+1
   adc VX+1
   sta LX+1
   clc
   lda LY
   adc VY
   sta LY
   lda LY+1
   adc VY+1
   sta LY+1
   rts

; Back to where it was across, and back the other way at half speed
Bounce
   lda PrevX
   sta LX
   lda PrevX+1
   sta LX+1
   sec                           ; VX = -VX / 2
   lda #0
   sbc VX
   sta VX
   lda #0
   sbc VX+1
   cmp #$80
   ror
   sta VX+1
   ror VX
   lda #$0c
   ldx #$11
   ldy #3
   jmp SndPlay

; PX, PY = LX, LY in whole pixels (signed)
ToPixels
   lda LX
   sta PX
   lda LX+1
   sta PX+1
   lda LY
   sta PY
   lda LY+1
   sta PY+1
   ldx #4
-  lda PX+1
   cmp #$80
   ror PX+1
   ror PX
   lda PY+1
   cmp #$80
   ror PY+1
   ror PY
   dex
   bne -
   rts

; ---- aiming ----

; zp_a16 = pen X - anchor X, zp_b16 = pen Y - anchor Y (signed)
PenFromAnchor
   sec
   lda PenSX
   sbc #<AnchorX
   sta zp_a16
   lda PenSX+1
   sbc #>AnchorX
   sta zp_a16+1
   sec
   lda PenSY
   sbc #AnchorY
   sta zp_b16
   lda #0
   sbc #0
   sta zp_b16+1
   rts

; zp_a16 = the mean of the last 8 latched X, as a sprite X, minus the anchor's X
MeanX
   lda #0
   sta zp_a16
   sta zp_a16+1
   ldx #7
-  lda Ring,x
   clc
   adc zp_a16
   sta zp_a16
   bcc +
   inc zp_a16+1
+  dex
   bpl -
   lsr zp_a16+1                  ; the sum of 8 $D013 values / 4 = the mean's sprite X
   ror zp_a16
   lsr zp_a16+1
   ror zp_a16
   sec
   lda zp_a16
   sbc #<AnchorX
   sta zp_a16
   lda zp_a16+1
   sbc #>AnchorX
   sta zp_a16+1
   rts

; A = a $D013 value with the left border's wrapped values ($E0 up) as 0
UnwrapLX
   cmp #$e0
   bcc +
   lda #0
+  rts

; Carry set if zp_a16 and zp_b16 are both within A of 0
Within
   sta zp_t0
   lda zp_a16
   ldx zp_a16+1
   jsr Near
   bcc +
   lda zp_b16
   ldx zp_b16+1
   jsr Near
+  rts

; Carry set if the signed 16-bit number X:A is within zp_t0 of 0
!zone Near
Near
   cpx #0
   beq +
   cpx #$ff
   bne .far
   eor #$ff                      ; -(X:A) for X = $FF
   clc
   adc #1
   beq .far                      ; -256
+  cmp zp_t0
   beq .near
   bcs .far
.near
   sec
   rts
.far
   clc
   rts

; PullX, PullY = zp_a16, zp_b16 clamped to +-MaxPull
ClampPull
   lda zp_a16
   ldx zp_a16+1
   jsr Clamp
   sta PullX
   lda zp_b16
   ldx zp_b16+1
   jsr Clamp
   sta PullY
   rts

!zone Clamp
Clamp
   cpx #0
   beq .pos
   cpx #$ff
   bne .sign
   cmp #256-MaxPull
   bcs .done
   lda #256-MaxPull
   rts
.sign
   txa
   bmi +
   lda #MaxPull
   rts
+  lda #256-MaxPull
   rts
.pos
   cmp #MaxPull
   bcc .done
   lda #MaxPull
.done
   rts

; A = |A| for a signed byte
Abs8
   bpl +
   eor #$ff
   clc
   adc #1
+  rts

; The loaf at the anchor plus the pull, and the launch speed: minus twice the pull
PullToLoaf
   lda PullX
   jsr SignExt
   clc
   lda #<AnchorX
   adc zp_t0
   sta zp_a16
   lda #>AnchorX
   adc zp_t1
   sta zp_a16+1
   jsr Times16
   lda zp_a16
   sta LX
   lda zp_a16+1
   sta LX+1
   lda PullY
   jsr SignExt
   clc
   lda #<AnchorY
   adc zp_t0
   sta zp_a16
   lda #>AnchorY
   adc zp_t1
   sta zp_a16+1
   jsr Times16
   lda zp_a16
   sta LY
   lda zp_a16+1
   sta LY+1
   lda PullX
   jsr Launch
   sta VX
   stx VX+1
   lda PullY
   jsr Launch
   sta VY
   stx VY+1
   rts

; zp_t1:zp_t0 = A sign-extended
SignExt
   sta zp_t0
   ldx #0
   cmp #$80
   bcc +
   dex
+  stx zp_t1
   rts

Times16
   ldx #4
-  asl zp_a16
   rol zp_a16+1
   dex
   bne -
   rts

; X:A = -2.5 * A (signed): -(2A + A/2), A/2 rounded down
Launch
   jsr SignExt
   lda zp_t1
   cmp #$80
   ror
   sta zp_t3
   lda zp_t0
   ror
   sta zp_t2
   asl zp_t0
   rol zp_t1
   clc
   lda zp_t0
   adc zp_t2
   sta zp_t0
   lda zp_t1
   adc zp_t3
   sta zp_t1
   sec
   lda #0
   sbc zp_t0
   pha
   lda #0
   sbc zp_t1
   tax
   pla
   rts

; Puts the dots where the loaf would be after 6, 12, ... frames
!zone DrawDots
DrawDots
   lda LX
   sta SimX
   lda LX+1
   sta SimX+1
   lda LY
   sta SimY
   lda LY+1
   sta SimY+1
   lda VY
   sta SimVY
   lda VY+1
   sta SimVY+1
   ldx #0
.dot
   stx DotN
   ldy #DotStep
-  clc
   lda SimVY
   adc #Gravity
   sta SimVY
   bcc +
   inc SimVY+1
+  clc
   lda SimX
   adc VX
   sta SimX
   lda SimX+1
   adc VX+1
   sta SimX+1
   clc
   lda SimY
   adc SimVY
   sta SimY
   lda SimY+1
   adc SimVY+1
   sta SimY+1
   dey
   bne -
   lda SimX
   sta zp_a16
   lda SimX+1
   sta zp_a16+1
   lda SimY
   sta zp_b16
   lda SimY+1
   sta zp_b16+1
   ldx #4
-  lda zp_a16+1
   cmp #$80
   ror zp_a16+1
   ror zp_a16
   lda zp_b16+1
   cmp #$80
   ror zp_b16+1
   ror zp_b16
   dex
   bne -
   lda zp_b16+1                  ; off the top: park it
   beq +
   lda #0
   sta zp_b16
+  lda zp_a16                    ; the dot's middle pixel is (1, 1)
   sec
   sbc #1
   sta zp_a16
   bcs +
   dec zp_a16+1
+  lda zp_b16
   beq +
   sec
   sbc #1
+  ldx DotN
   pha
   txa
   clc
   adc #DotSpr0
   tax
   pla
   jsr SetSprPos
   ldx DotN
   inx
   cpx #NumDots
   beq +
   jmp .dot
+  lda VIC_SprEn
   ora #%01111100
   sta VIC_SprEn
   rts

HideDots
   lda VIC_SprEn
   and #%10000011
   sta VIC_SprEn
   rts

; ---- drawing ----

DrawLoaf
   jsr ToPixels
DrawLoafPx
   sec                           ; the loaf's middle pixel is (12, 10)
   lda PX
   sbc #12
   sta zp_a16
   lda PX+1
   sbc #0
   sta zp_a16+1
   lda PY+1
   beq +
   lda #0                        ; off the top
   beq ++
+  lda PY
   sec
   sbc #10
   bcs ++
   lda #0
++ ldx #LoafSpr
   jsr SetSprPos
   lda VIC_SprEn
   ora #1 << LoafSpr
   sta VIC_SprEn
   rts

ResetLoaf
   lda #StReady
   sta State
   lda #0
   sta PullX
   sta PullY
   jsr PullToLoaf
   jsr DrawLoaf
   jsr HideDots
   jsr Hint
   !scr "press on the loaf to grab it", 0
   rts

; jsr Hint / !scr "up to 28 characters", 0: the hint line, under the title
Hint
   lda #<(Screen+40*2+6)
   sta zp_ptr
   lda #>(Screen+40*2+6)
   sta zp_ptr+1
   ldy #27
   lda #$20
-  sta (zp_ptr),y
   dey
   bpl -
   pla
   sta zp_ip
   pla
   sta zp_ip+1
   ldy #1
-  lda (zp_ip),y
   beq +
   dey
   sta (zp_ptr),y
   iny
   iny
   bne -
+  tya
   clc
   adc zp_ip
   tax
   lda zp_ip+1
   adc #0
   pha
   txa
   pha
   rts

DrawStatus
   lda #<(Screen+35)
   sta zp_ptr
   lda #>(Screen+35)
   sta zp_ptr+1
   lda Throws
   jmp Print2Dec

!zone DrawLevel
DrawLevel
   lda #$20
   ldx #TextCol
   jsr ClearScreen
   jsr PrintAt
   !word Screen+1
   !scr "loaf lob", 0
   jsr PrintAt
   !word Screen+12
   !scr "level   of 6", 0
   lda Level                     ; one digit: "level 1 of 6"
   clc
   adc #$31
   sta Screen+18
   jsr PrintAt
   !word Screen+28
   !scr "loaves", 0
   jsr DrawStatus
   ldx #39                       ; grass, then earth
-  lda #Block
   sta Screen+40*22,x
   sta Screen+40*23,x
   sta Screen+40*24,x
   lda #5
   sta ColorRAM+40*22,x
   lda #9
   sta ColorRAM+40*23,x
   sta ColorRAM+40*24,x
   dex
   bpl -
   ldx #SlingCells-1             ; the sling
-  ldy SlingOff,x
   lda #Block
   sta Screen+40*17,y
   lda #9
   sta ColorRAM+40*17,y
   dex
   bpl -
   lda WallOn
   beq .bin
   ldy Level                     ; the wall or ledge, rows WallR-21
   lda LvWallR,y
   tax
-  lda RowLo,x
   sta zp_ptr
   sta zp_ptr2
   lda RowHi,x
   sta zp_ptr+1
   clc
   adc #>(ColorRAM-Screen)
   sta zp_ptr2+1
   ldy Level
   lda LvWallC2,y
   sta zp_t0
   lda LvWallCol,y
   sta zp_t1
   lda LvWallC1,y
   tay
-- lda #Block
   sta (zp_ptr),y
   lda zp_t1
   sta (zp_ptr2),y
   cpy zp_t0
   iny
   bcc --
   inx
   cpx #22
   bne -
.bin
   lda BinX
   sta zp_a16
   lda BinX+1
   sta zp_a16+1
   lda BinY
   ldx #BinSpr
   jsr SetSprPos
   ldy Level
   lda LvBinW,y
   cmp #48
   lda #0
   bcc +
   lda #1 << BinSpr
+  sta VIC_SprExpX
   lda VIC_SprEn
   ora #1 << BinSpr
   sta VIC_SprEn
   rts

; The level's numbers, from its table row
SetupLevel
   ldy Level
   lda LvBinXLo,y
   sta BinX
   lda LvBinXHi,y
   sta BinX+1
   lda LvBinY,y
   sta BinY
   clc
   adc #3
   sta BinTop
   lda LvBinW,y
   sta zp_t0
   ; SuccL = BinX+4, SuccR = BinX+W-4, BoxL = BinX-2, BoxR = BinX+W+2
   lda #4
   jsr BinPlus
   sta SuccL
   stx SuccL+1
   lda zp_t0
   sec
   sbc #4
   jsr BinPlus
   sta SuccR
   stx SuccR+1
   lda #$fe
   jsr BinPlus
   dex                           ; -2, not +254
   sta BoxL
   stx BoxL+1
   lda zp_t0
   clc
   adc #2
   jsr BinPlus
   sta BoxR
   stx BoxR+1
   ; the wall: columns C1-C2 from row R down, so X 24+8*C1-4 to 24+8*C2+11, Y from 50+8*R-5
   lda LvWallC1,y
   sta WallOn
   beq +
   jsr ColX
   sec
   sbc #4
   sta WallL
   txa
   sbc #0
   sta WallL+1
   lda LvWallC2,y
   jsr ColX
   clc
   adc #11
   sta WallR
   txa
   adc #0
   sta WallR+1
   lda LvWallR,y
   asl
   asl
   asl
   clc
   adc #50-LoafHalfH
   sta WallTop
+  rts

; X:A = BinX + A
BinPlus
   clc
   adc BinX
   pha
   lda BinX+1
   adc #0
   tax
   pla
   rts

; X:A = 24 + 8 * A
ColX
   ldx #0
   stx zp_t1
   asl
   rol zp_t1
   asl
   rol zp_t1
   asl
   rol zp_t1
   clc
   adc #24
   pha
   lda zp_t1
   adc #0
   tax
   pla
   rts


; ---- tables ----

StReady     = 0
StPull      = 1
StFly       = 2
StDone      = 3

; bin left X (sprite), top Y, width (48 = stretched); the wall's columns, top row and color
;  (columns 0 = none). Level 5's "wall" is a ledge the bin stands on.
LvBinXLo   !byte <200, <290, <232, <280, <256, <272
LvBinXHi   !byte >200, >290, >232, >280, >256, >272
LvBinY     !byte 205, 205, 205, 205, 165, 205
LvBinW     !byte 48, 48, 48, 48, 48, 24
LvWallC1   !byte 0, 0, 17, 21, 29, 19
LvWallC2   !byte 0, 0, 18, 22, 34, 20
LvWallR    !byte 0, 0, 17, 16, 18, 14
LvWallCol  !byte 0, 0, 2, 2, 12, 2

SlingOff   !byte 4, 6, 40+4, 40+6, 80+4, 80+5, 80+6, 120+5, 160+5
SlingCells = 9
RowLo
!for r, 0, 24 {
   !byte <(Screen + r*40)
}
RowHi
!for r, 0, 24 {
   !byte >(Screen + r*40)
}
Jingle     !byte $22, $2b, $33, $44

; ---- state ----

State      !byte 0
Level      !byte 0
Throws     !byte 0
Note       !byte 0
DotN       !byte 0
PullX      !byte 0
PullY      !byte 0
Ring       !fill 8, 0
RingIdx    !byte 0
LX         !word 0
LY         !word 0
VX         !word 0
VY         !word 0
PX         !word 0
PY         !word 0
PrevX      !word 0
PrevPY     !word 0
SimX       !word 0
SimY       !word 0
SimVY      !word 0
BinX       !word 0
BinY       !byte 0
BinTop     !byte 0
SuccL      !word 0
SuccR      !word 0
BoxL       !word 0
BoxR       !word 0
WallOn     !byte 0
WallL      !word 0
WallR      !word 0
WallTop    !byte 0

LoafSprite                       ; centre at (12, 10)
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %01111110, %00000000
   !byte %00000011, %11111111, %11000000
   !byte %00001111, %11111111, %11110000
   !byte %00011111, %10111110, %11111000
   !byte %00111111, %01111101, %11110100
   !byte %00111110, %11111011, %11101110
   !byte %01111101, %11110111, %11011110
   !byte %01111111, %11111111, %11111111
   !byte %01111111, %11111111, %11111111
   !byte %00111111, %11111111, %11111111
   !byte %00111111, %11111111, %11111110
   !byte %00011111, %11111111, %11111100
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
BinSprite
   !byte %00000000, %00000000, %00000000
   !byte %01111111, %11111111, %11111110
   !byte %11111111, %11111111, %11111111
   !byte %01111111, %11111111, %11111110
   !byte %00111110, %11110111, %01111100
   !byte %00111110, %11110111, %01111100
   !byte %00111110, %11110111, %01111100
   !byte %00111110, %11110111, %01111100
   !byte %00111110, %11110111, %01111100
   !byte %00111110, %11110111, %01111100
   !byte %00111110, %11110111, %01111100
   !byte %00111110, %11110111, %01111100
   !byte %00011110, %11110111, %01111000
   !byte %00011110, %11110111, %01111000
   !byte %00011110, %11110111, %01111000
   !byte %00011110, %11110111, %01111000
   !byte %00011110, %11110111, %01111000
   !byte %00011110, %11110111, %01111000
   !byte %00011110, %11110111, %01111000
   !byte %00011110, %11110111, %01111000
   !byte %00011111, %11111111, %11111000
DotSprite
   !byte %11100000, %00000000, %00000000
   !byte %11100000, %00000000, %00000000
   !byte %11100000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
