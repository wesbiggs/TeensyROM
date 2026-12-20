; SPDX-License-Identifier: MIT
;
; Prism Pop: a gem-matching puzzle for the light pen, to show off the TeensyROM+ USB Mouse Light
;  Pen (and any real light pen).
;
; Tap a gem, then tap one next to it (or drag onto it) to swap them. A swap that lines up three
;  or more of a kind clears them, the gems above fall into the gaps, and new ones drop in from the
;  top; a fall that lines up more is a chain, worth more. A swap that lines up nothing is undone.
;  You have 30 moves. When no swap can line anything up, the board is dealt again.
;
; The board is 8 x 8 cells of 3 x 3 characters (24 pixels), so a cell is 12 $D013 units wide
;  and 24 lines high, three of the TR's 8-pixel steps across.

   !convtab scr

   * = $0801
   !word BasicEnd, 2026
   !byte $9e
   !byte (Start/1000)+$30, ((Start/100)%10)+$30, ((Start/10)%10)+$30, (Start%10)+$30
   !byte 0
BasicEnd
   !word 0

   !src "source/Common.asm"

Charset     = $3800
SprData     = $3000
GemChars    = $40             ; screen code of gem 0's first character; each gem takes 9
Empty       = $ff
NumGems     = 6
StartMoves  = 30
BoardCol    = 1
PanelCol    = 26
CellX0      = 16              ; $D013 at the board's left edge (column 1, sprite X 32)
CellY0      = 51              ; raster line at the board's top edge (row 0)
PanelRow    = Screen+PanelCol

Start
   lda #6
   sta VIC_Border
   lda #0
   sta VIC_Backgnd
   sta VIC_SprEn
   sta VIC_SprExpX
   sta VIC_SprExpY
   sta VIC_SprMC
   jsr MakeCharset
   lda #$1e                      ; screen $0400, characters $3800
   sta VIC_MemPtr
   lda #$20
   ldx #1
   jsr ClearScreen
   ldx #62
-  lda CrossSprite,x
   sta SprData,x
   dex
   bpl -
   lda #SprData/64
   sta SprPtrs+CursorSpr
   lda #7
   sta CursorUpCol
   lda #1
   sta CursorDownCol
   jsr SndInit
   jsr PenInit
   jsr RandSeed
   lda #0                        ; single reads pick the cell, so no dithering
   jsr SetTRDither
   jsr DrawLabels

NewGame
   lda #0
   sta Score
   sta Score+1
   sta Score+2
   sta BestChain
   sta FlashOn
   lda #StartMoves
   sta Moves
   jsr GenBoard
   lda #Empty
   sta Sel
   sta DragFrom
   jsr DrawBoard
   jsr DrawPanel
   jsr ClearMsg

; ---- waiting for the player ----
Idle
   jsr Frame
   lda Sel                       ; the selected gem blinks
   cmp #Empty
   beq +
   lda FrameCount
   and #8
   sta FlashOn
   ldx Sel
   jsr DrawCell
+  lda PenPressed
   bne .press
   jmp .drag

.press
   jsr PenCell
   tay
   cpy #Empty
   bne +
   jsr Deselect                  ; a tap off the board drops the selection
   jmp Idle
+  ldx Sel
   cpx #Empty
   beq .select
   jsr Adjacent
   bcc +
   jsr TrySwap
   jmp .turn
+  cpy Sel
   bne .select
   jsr Deselect                  ; a second tap on the same gem drops it
   jmp Idle
.select
   tya
   pha
   jsr Deselect
   pla
   sta Sel
   sta DragFrom
   tax
   lda #1
   sta Flags,x
   lda #$40
   ldx #$11
   ldy #2
   jsr SndPlay
   jmp Idle

.drag                            ; held down on the selected gem and moved onto a neighbor
   lda PenReleased
   beq +
   lda #Empty
   sta DragFrom
   jmp Idle
+  lda PenDown
   bne +
   jmp Idle
+  ldx DragFrom
   cpx #Empty
   bne +
   jmp Idle
+  cpx Sel
   beq +
   jmp Idle
+  jsr PenCell
   tay
   cpy #Empty
   bne +
   jmp Idle
+  ldx DragFrom
   jsr Adjacent
   bcs +
   jmp Idle
+  jsr TrySwap

.turn
   lda Moves
   beq GameOver
   jmp Idle

GameOver
   jsr PrintAt
   !word PanelRow+40*21
   !scr "game over!", 0
   jsr PrintAt
   !word PanelRow+40*23
   !scr "tap to play", 0
   lda #$10
   ldx #$21
   ldy #30
   jsr SndPlay
   lda #$ff
   sta SndSweep
   lda #50                       ; long enough that the last tap doesn't start a game
   jsr WaitFrames
-  jsr Frame
   lda PenPressed
   beq -
   jmp NewGame

; ---- a move ----

; Swaps cells X and Y; keeps it if it lines something up, then clears, drops and scores
TrySwap
   stx SwA
   sty SwB
   jsr Deselect
   lda #Empty
   sta DragFrom
   ldx SwA
   ldy SwB
   jsr Swap
   ldx SwA
   jsr DrawCell
   ldx SwB
   jsr DrawCell
   lda #$30
   ldx #$11
   ldy #3
   jsr SndPlay
   lda #6
   jsr WaitFrames
   ldx SwA
   jsr MatchAt
   bcs .good
   ldx SwB
   jsr MatchAt
   bcs .good
   lda #$06                      ; nothing lined up: buzz and swap back
   ldx #$81
   ldy #10
   jsr SndPlay
   lda #8
   jsr WaitFrames
   ldx SwA
   ldy SwB
   jsr Swap
   ldx SwA
   jsr DrawCell
   ldx SwB
   jsr DrawCell
   rts
.good
   dec Moves
   jsr DrawPanel
   jsr Resolve
   lda Moves
   beq +
   jsr HasAnyMove
   bcs +
   jsr PrintAt
   !word PanelRow+40*21
   !scr "no moves!", 0
   jsr PrintAt
   !word PanelRow+40*22
   !scr "new board..", 0
   lda #75
   jsr WaitFrames
   jsr GenBoard
   jsr DrawBoard
   jsr ClearMsg
+  rts

; Clears every run of three or more, drops the gems above, fills from the top, and repeats
;  while the falls line up more (each repeat a step further along the chain)
Resolve
   lda #0
   sta Chain
.loop
   jsr ClearFlags
   jsr MarkMatches
   bne +
   jmp .done
+  sta Cleared
   inc Chain
   lda Chain                     ; 10 points a gem, times the chain step (9 at most)
   cmp #10
   bcc +
   lda #9
+  asl
   asl
   asl
   asl
   sta Points
   ldx Cleared
-  lda Points
   jsr AddScore
   dex
   bne -
   lda Chain
   asl
   asl
   asl
   clc
   adc #$20
   ldx #$11
   ldy #14
   jsr SndPlay
   lda #2
   sta SndSweep
   lda #6
   sta FlashN
-  lda FlashOn
   eor #1
   sta FlashOn
   jsr DrawFlagged
   lda #4
   jsr WaitFrames
   dec FlashN
   bne -
   ldx #63
-  lda Flags,x
   beq +
   lda #Empty
   sta Board,x
   lda #0
   sta Flags,x
+  dex
   bpl -
   jsr DrawBoard
   jsr DrawPanel
-  lda #3
   jsr WaitFrames
   jsr FallStep
   php
   jsr DrawBoard
   plp
   bcs -
   jmp .loop
.done
   lda Chain
   cmp BestChain
   bcc +
   sta BestChain
+  jmp DrawPanel

; ---- the board ----

; Deals a board with no run of three and at least one move
GenBoard
   ldx #63
-  lda #Empty
   sta Board,x
   lda #0
   sta Flags,x
   dex
   bpl -
   inx
-  lda #NumGems
   jsr RandMod
   sta Board,x
   jsr MatchAt                   ; only the cells dealt so far count
   bcs -
   inx
   cpx #64
   bne -
   jsr HasAnyMove
   bcc GenBoard
   rts

; Moves every gem with a gap under it down one cell, and puts new gems in the gaps on the top row.
;  Carry set if anything moved.
FallStep
   lda #0
   sta Moved
   ldx #63
-  lda Board,x
   cmp #Empty
   bne +
   lda Board-8,x
   cmp #Empty
   beq +
   sta Board,x
   lda #Empty
   sta Board-8,x
   inc Moved
+  dex
   cpx #8
   bcs -
   ldx #7
-  lda Board,x
   cmp #Empty
   bne +
   lda #NumGems
   jsr RandMod
   sta Board,x
   inc Moved
+  dex
   bpl -
   lda Moved
   cmp #1
   rts

; Flags every cell in a run of three or more. A = how many (Z set if none).
MarkMatches
   lda #0
   sta Cleared
   ldx #63
-  jsr MatchAt
   bcc +
   lda #1
   sta Flags,x
   inc Cleared
+  dex
   bpl -
   lda Cleared
   rts

ClearFlags
   ldx #63
   lda #0
-  sta Flags,x
   dex
   bpl -
   rts

; Carry set if cell X is in a run of three or more across or down. Keeps X.
!zone MatchAt
MatchAt
   stx zp_t1
   lda Board,x
   cmp #Empty
   bne +
   jmp .no
+  sta zp_t0
   lda #1
   sta zp_t2
   txa
   and #7
   sta zp_t3                     ; column
   tay                           ; steps left
-  cpy #0
   beq .right
   dex
   lda Board,x
   cmp zp_t0
   bne .right
   inc zp_t2
   dey
   jmp -
.right
   lda #7
   sec
   sbc zp_t3
   tay
   ldx zp_t1
-  cpy #0
   beq .across
   inx
   lda Board,x
   cmp zp_t0
   bne .across
   inc zp_t2
   dey
   jmp -
.across
   lda zp_t2
   cmp #3
   bcs .yes
   lda #1
   sta zp_t2
   lda zp_t1
   lsr
   lsr
   lsr
   sta zp_t3                     ; row
   tay                           ; steps up
   ldx zp_t1
-  cpy #0
   beq .down
   txa
   sec
   sbc #8
   tax
   lda Board,x
   cmp zp_t0
   bne .down
   inc zp_t2
   dey
   jmp -
.down
   lda #7
   sec
   sbc zp_t3
   tay
   ldx zp_t1
-  cpy #0
   beq .updown
   txa
   clc
   adc #8
   tax
   lda Board,x
   cmp zp_t0
   bne .updown
   inc zp_t2
   dey
   jmp -
.updown
   lda zp_t2
   cmp #3
   bcs .yes
.no
   ldx zp_t1
   clc
   rts
.yes
   ldx zp_t1
   sec
   rts

; Swaps cells X and Y. Keeps X and Y.
Swap
   lda Board,x
   pha
   lda Board,y
   sta Board,x
   pla
   sta Board,y
   rts

; Carry set if some swap of neighbors lines up a run
!zone HasAnyMove
HasAnyMove
   ldx #0
.loop
   txa
   and #7
   cmp #7
   beq .vert
   txa
   tay
   iny
   jsr SwapMatches
   bcs .yes
.vert
   cpx #56
   bcs .next
   txa
   clc
   adc #8
   tay
   jsr SwapMatches
   bcs .yes
.next
   inx
   cpx #64
   bne .loop
   clc
   rts
.yes
   sec
   rts

; Carry set if swapping cells X and Y would line up a run. Leaves the board as it was; keeps X.
!zone SwapMatches
SwapMatches
   stx SwA
   sty SwB
   jsr Swap
   jsr MatchAt
   bcs .yes
   ldx SwB
   jsr MatchAt
   bcs .yes
   ldx SwA
   ldy SwB
   jsr Swap
   clc
   rts
.yes
   ldx SwA
   ldy SwB
   jsr Swap
   sec
   rts

; Carry set if cells X and Y are side by side or one above the other
!zone Adjacent
Adjacent
   stx zp_t0
   tya
   sec
   sbc zp_t0
   cmp #8
   beq .yes
   cmp #$f8
   beq .yes
   cmp #1
   bne +
   txa
   and #7
   cmp #7
   beq .no
   bne .yes
+  cmp #$ff
   bne .no
   txa
   and #7
   beq .no
.yes
   sec
   rts
.no
   clc
   rts

; The cell under the pen's last latch, or Empty off the board
!zone PenCell
PenCell
   lda PenLX
   sec
   sbc #CellX0
   bcc .none
   ldx #0
-  cmp #12
   bcc +
   sbc #12
   inx
   cpx #8
   bne -
   beq .none
+  stx zp_t0
   lda PenLY
   sec
   sbc #CellY0
   bcc .none
   ldx #0
-  cmp #24
   bcc +
   sbc #24
   inx
   cpx #8
   bne -
   beq .none
+  txa
   asl
   asl
   asl
   ora zp_t0
   rts
.none
   lda #Empty
   rts

Deselect
   ldx Sel
   cpx #Empty
   beq +
   lda #0
   sta Flags,x
   lda #Empty
   sta Sel
   jsr DrawCell
+  rts

; ---- drawing ----

!zone DrawCell
; Draws cell X (kept): its gem's 9 characters in its color, white while flagged and FlashOn
DrawCell
   lda CellLo,x
   sta zp_ptr
   sta zp_ptr2
   lda CellHi,x
   sta zp_ptr+1
   clc
   adc #>(ColorRAM-Screen)
   sta zp_ptr2+1
   lda Board,x
   cmp #Empty
   bne +
   lda #$20
   sta zp_t0
   lda #0
   sta zp_t1
   sta zp_t2
   beq .draw
+  tay
   lda GemColor,y
   sta zp_t1
   lda GemFirst,y
   sta zp_t0
   lda #1
   sta zp_t2
   lda Flags,x
   beq .draw
   lda FlashOn
   beq .draw
   lda #1
   sta zp_t1
.draw
   stx zp_t3
   ldx #0
-  ldy CellOff,x
   lda zp_t0
   sta (zp_ptr),y
   lda zp_t1
   sta (zp_ptr2),y
   lda zp_t0
   clc
   adc zp_t2
   sta zp_t0
   inx
   cpx #9
   bne -
   ldx zp_t3
   rts

DrawBoard
   ldx #63
-  jsr DrawCell
   dex
   bpl -
   rts

DrawFlagged
   ldx #63
-  lda Flags,x
   beq +
   jsr DrawCell
+  dex
   bpl -
   rts

DrawLabels
   jsr PrintAt
   !word PanelRow+40*1
   !scr "prism pop", 0
   ldx #8
   lda #3
-  sta ColorRAM+PanelCol+40*1,x
   dex
   bpl -
   jsr PrintAt
   !word PanelRow+40*4
   !scr "score", 0
   jsr PrintAt
   !word PanelRow+40*7
   !scr "moves left", 0
   jsr PrintAt
   !word PanelRow+40*10
   !scr "best chain", 0
   jsr PrintAt
   !word PanelRow+40*13
   !scr "tap a gem,", 0
   jsr PrintAt
   !word PanelRow+40*14
   !scr "then tap or", 0
   jsr PrintAt
   !word PanelRow+40*15
   !scr "drag onto a", 0
   jsr PrintAt
   !word PanelRow+40*16
   !scr "neighbor to", 0
   jsr PrintAt
   !word PanelRow+40*17
   !scr "swap. line up", 0
   jsr PrintAt
   !word PanelRow+40*18
   !scr "three or more.", 0
   ldx #13
   lda #15                       ; help text in light grey
-  sta ColorRAM+PanelCol+40*13,x
   sta ColorRAM+PanelCol+40*14,x
   sta ColorRAM+PanelCol+40*15,x
   sta ColorRAM+PanelCol+40*16,x
   sta ColorRAM+PanelCol+40*17,x
   sta ColorRAM+PanelCol+40*18,x
   dex
   bpl -
   rts

DrawPanel
   lda #<(PanelRow+40*5)
   sta zp_ptr
   lda #>(PanelRow+40*5)
   sta zp_ptr+1
   jsr PrintScore
   lda #<(PanelRow+40*8)
   sta zp_ptr
   lda #>(PanelRow+40*8)
   sta zp_ptr+1
   lda Moves
   jsr Print2Dec
   lda #<(PanelRow+40*11)
   sta zp_ptr
   lda #>(PanelRow+40*11)
   sta zp_ptr+1
   lda BestChain
   jmp Print2Dec

ClearMsg
   ldx #12
   lda #$20
-  sta PanelRow+40*21,x
   sta PanelRow+40*22,x
   sta PanelRow+40*23,x
   dex
   bpl -
   rts

; The character set: the ROM's first 64 characters (letters, digits, punctuation), then the gems,
;  each 24 x 24 art cut into its 9 characters in screen order
MakeCharset
   sei
   lda $01
   pha
   lda #$33                      ; character ROM in at $D000
   sta $01
   ldx #0
-  lda $d000,x
   sta Charset,x
   lda $d100,x
   sta Charset+$100,x
   inx
   bne -
   pla
   sta $01
   cli
   lda #<GemArt
   sta zp_ptr
   lda #>GemArt
   sta zp_ptr+1
   lda #<(Charset+GemChars*8)
   sta zp_ptr2
   lda #>(Charset+GemChars*8)
   sta zp_ptr2+1
   lda #NumGems
   sta zp_t0
.gem
   ldx #0
-  ldy Perm,x
   lda (zp_ptr),y
   pha
   txa
   tay
   pla
   sta (zp_ptr2),y
   inx
   cpx #72
   bne -
   clc
   lda zp_ptr
   adc #72
   sta zp_ptr
   bcc +
   inc zp_ptr+1
+  clc
   lda zp_ptr2
   adc #72
   sta zp_ptr2
   bcc +
   inc zp_ptr2+1
+  dec zp_t0
   bne .gem
   rts

; ---- tables ----

CellLo
!for r, 0, 7 {
   !for c, 0, 7 {
      !byte <(Screen + r*120 + BoardCol + c*3)
   }
}
CellHi
!for r, 0, 7 {
   !for c, 0, 7 {
      !byte >(Screen + r*120 + BoardCol + c*3)
   }
}
CellOff    !byte 0, 1, 2, 40, 41, 42, 80, 81, 82
GemColor   !byte 3, 2, 5, 7, 4, 8      ; cyan diamond, red circle, green square, yellow triangle,
                                       ;  purple hexagon, orange star
GemFirst
!for g, 0, 5 {
   !byte GemChars + g*9
}
; Perm[k*8+y] = the art byte for row y of character k: art is 24 rows of 3 bytes
Perm
!for k, 0, 8 {
   !for yy, 0, 7 {
      !byte ((k DIV 3)*8 + yy)*3 + (k % 3)
   }
}

; ---- state ----

Board      !fill 64, Empty
Flags      !fill 64, 0
Sel        !byte Empty
DragFrom   !byte Empty
SwA        !byte 0
SwB        !byte 0
Moves      !byte 0
Chain      !byte 0
BestChain  !byte 0
Cleared    !byte 0
Points     !byte 0
Moved      !byte 0
FlashOn    !byte 0
FlashN     !byte 0

GemArt
; diamond
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00011000, %00000000
   !byte %00000000, %00111100, %00000000
   !byte %00000000, %01111110, %00000000
   !byte %00000000, %11111111, %00000000
   !byte %00000001, %11111111, %10000000
   !byte %00000011, %11111111, %11000000
   !byte %00000111, %11100111, %11100000
   !byte %00001111, %11000011, %11110000
   !byte %00011111, %10011001, %11111000
   !byte %00111111, %00111100, %11111100
   !byte %00111111, %00111100, %11111100
   !byte %00011111, %10011001, %11111000
   !byte %00001111, %11000011, %11110000
   !byte %00000111, %11100111, %11100000
   !byte %00000011, %11111111, %11000000
   !byte %00000001, %11111111, %10000000
   !byte %00000000, %11111111, %00000000
   !byte %00000000, %01111110, %00000000
   !byte %00000000, %00111100, %00000000
   !byte %00000000, %00011000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
; circle
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %11111111, %00000000
   !byte %00000011, %11111111, %11000000
   !byte %00000111, %11111111, %11100000
   !byte %00001111, %11100111, %11110000
   !byte %00011111, %10000001, %11111000
   !byte %00011111, %00111100, %11111000
   !byte %00111110, %01111110, %01111100
   !byte %00111100, %11111111, %00111100
   !byte %00111101, %11111111, %10111100
   !byte %00111001, %11111111, %10011100
   !byte %00111001, %11111111, %10011100
   !byte %00111101, %11111111, %10111100
   !byte %00111100, %11111111, %00111100
   !byte %00111110, %01111110, %01111100
   !byte %00011111, %00111100, %11111000
   !byte %00011111, %10000001, %11111000
   !byte %00001111, %11100111, %11110000
   !byte %00000111, %11111111, %11100000
   !byte %00000011, %11111111, %11000000
   !byte %00000000, %11111111, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
; square
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00011111, %11111111, %11111000
   !byte %00011111, %11111111, %11111000
   !byte %00011111, %11111111, %11111000
   !byte %00011100, %00000000, %00111000
   !byte %00011101, %11111111, %10111000
   !byte %00011101, %11111111, %10111000
   !byte %00011101, %11111111, %10111000
   !byte %00011101, %11111111, %10111000
   !byte %00011101, %11111111, %10111000
   !byte %00011101, %11111111, %10111000
   !byte %00011101, %11111111, %10111000
   !byte %00011101, %11111111, %10111000
   !byte %00011101, %11111111, %10111000
   !byte %00011101, %11111111, %10111000
   !byte %00011100, %00000000, %00111000
   !byte %00011111, %11111111, %11111000
   !byte %00011111, %11111111, %11111000
   !byte %00011111, %11111111, %11111000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
; triangle
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00011000, %00000000
   !byte %00000000, %00011000, %00000000
   !byte %00000000, %00111100, %00000000
   !byte %00000000, %00111100, %00000000
   !byte %00000000, %01111110, %00000000
   !byte %00000000, %01111110, %00000000
   !byte %00000000, %11111111, %00000000
   !byte %00000000, %11111111, %00000000
   !byte %00000001, %11111111, %10000000
   !byte %00000011, %11111111, %11000000
   !byte %00000011, %11111111, %11000000
   !byte %00000111, %11111111, %11100000
   !byte %00000111, %11111111, %11100000
   !byte %00001111, %11111111, %11110000
   !byte %00001111, %11111111, %11110000
   !byte %00011111, %11111111, %11111000
   !byte %00011111, %11111111, %11111000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
; hexagon
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000001, %11111111, %10000000
   !byte %00000011, %11111111, %11000000
   !byte %00000011, %11111111, %11000000
   !byte %00000111, %11000011, %11100000
   !byte %00001111, %10011001, %11110000
   !byte %00001111, %10111101, %11110000
   !byte %00011111, %00111100, %11111000
   !byte %00011110, %01111110, %01111000
   !byte %00111110, %11111111, %01111100
   !byte %01111100, %11111111, %00111110
   !byte %01111100, %11111111, %00111110
   !byte %00111110, %11111111, %01111100
   !byte %00011110, %01111110, %01111000
   !byte %00011111, %00111100, %11111000
   !byte %00001111, %10111101, %11110000
   !byte %00001111, %10011001, %11110000
   !byte %00000111, %11000011, %11100000
   !byte %00000011, %11111111, %11000000
   !byte %00000011, %11111111, %11000000
   !byte %00000001, %11111111, %10000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
; star
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00011000, %00000000
   !byte %00000000, %00111100, %00000000
   !byte %00000000, %00111100, %00000000
   !byte %00000000, %00111100, %00000000
   !byte %00000000, %01111110, %00000000
   !byte %00000000, %01111110, %00000000
   !byte %00011110, %01111110, %01111000
   !byte %00111111, %11111111, %11111100
   !byte %00111111, %11111111, %11111100
   !byte %00111111, %11111111, %11111100
   !byte %00011111, %11111111, %11111000
   !byte %00000111, %11111111, %11100000
   !byte %00000001, %11111111, %10000000
   !byte %00000001, %11111111, %10000000
   !byte %00000011, %11111111, %11000000
   !byte %00000011, %11111111, %11000000
   !byte %00000111, %11100111, %11100000
   !byte %00000111, %11100111, %11100000
   !byte %00000111, %11000011, %11100000
   !byte %00000111, %00000000, %11100000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
   !byte %00000000, %00000000, %00000000
