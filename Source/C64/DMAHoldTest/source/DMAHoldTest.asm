; DMAHoldTest: whether holding the C64 by DMA, with nothing driving its address bus, damages
; its RAM, and how long a stretch of float that takes.
;
; Launch it with the Special IO set to Debug: IOH_Debug's routine FTHoldCycle + N holds the C64
; in turns of F uS floating and D uS driven (fixed-address DMA reads) until it has floated N
; seconds in all. The screen is the one SinePlot showed the damage on: a hi-res bitmap at $2000,
; all clear, its colors at $0400. Damage shows up as lit pixels or colored cells while the
; program waits for a key; it then counts the bytes that changed and lists the first few.

   !cpu 6510

CHROUT   = $ffd2
CHRIN    = $ffcf
GETIN    = $ffe4
LINPRT   = $bdcd       ; prints A (high) / X (low) as an unsigned decimal
NDX      = $c6         ; keys in the keyboard buffer

FTCommand = $def0      ; W: command, R: status
FTRoutine = $def1
FTFloat   = $def2      ; uS, lo/hi
FTDrive   = $def4      ; uS, lo/hi
FTIdent   = $deff

CmdRoutine  = 3
StBusy      = 1
StDone      = 2
HoldCycle   = 80       ; IOH_Debug's FTHoldCycle
Seconds     = 10       ; of floating, in all

Bitmap   = $2000
BitmapPages = 32
Colors   = $0400
ColorPages  = 4
Color    = $10         ; white pixels on black
MaxListed = 4

Ptr      = $fb
Num      = $fd         ; ReadNum's result

   * = $0801
   !word BasicEnd
   !word 2026
   !byte $9e
   !byte (SysAddress/1000)+$30
   !byte ((SysAddress/100)%10)+$30
   !byte ((SysAddress/10)%10)+$30
   !byte SysAddress%10+$30
   !byte $00
BasicEnd
   !word $0000

SysAddress
   lda FTIdent
   cmp #'F'
   beq +
   lda #<MsgNoTR
   ldy #>MsgNoTR
   jmp PrintMsg
+
-- lda #<MsgFloat
   ldy #>MsgFloat
   jsr PrintMsg
   jsr ReadNum
   bcs --
   lda Num
   ora Num+1
   beq --                 ; the TR refuses a hold that never floats
   lda Num
   sta FloatuS
   lda Num+1
   sta FloatuS+1
-- lda #<MsgDrive
   ldy #>MsgDrive
   jsr PrintMsg
   jsr ReadNum
   bcs --
   lda Num
   sta DriveuS
   lda Num+1
   sta DriveuS+1

   ldx #BitmapPages       ; the screen
   lda #>Bitmap
   ldy #0
   jsr Fill
   ldx #ColorPages
   lda #>Colors
   ldy #Color
   jsr Fill
   lda $d011
   sta SaveD011
   ora #$20
   sta $d011
   lda $d018
   sta SaveD018
   ora #$08
   sta $d018

   lda FloatuS            ; the hold: the TR takes the bus on the command write
   sta FTFloat
   lda FloatuS+1
   sta FTFloat+1
   lda DriveuS
   sta FTDrive
   lda DriveuS+1
   sta FTDrive+1
   lda #HoldCycle + Seconds
   sta FTRoutine
   lda #CmdRoutine
   sta FTCommand
-  lda FTCommand
   cmp #StBusy
   beq -
   sta Status

   lda #0                 ; the screen stays up until a key
   sta NDX
-  jsr GETIN
   beq -

   lda #0                 ; the damage, before text mode writes to $0400
   sta Changed
   sta Changed+1
   sta Listed
   ldx #BitmapPages
   lda #>Bitmap
   ldy #0
   jsr Scan
   ldx #ColorPages
   lda #>Colors
   ldy #Color
   jsr Scan

   lda SaveD011
   sta $d011
   lda SaveD018
   sta $d018
   lda #<MsgResult
   ldy #>MsgResult
   jsr PrintMsg
   ldx FloatuS
   lda FloatuS+1
   jsr LINPRT
   lda #<MsgResult2
   ldy #>MsgResult2
   jsr PrintMsg
   ldx DriveuS
   lda DriveuS+1
   jsr LINPRT
   lda #<MsgResult3
   ldy #>MsgResult3
   jsr PrintMsg
   lda Status
   cmp #StDone
   beq +
   lda #<MsgStatus
   ldy #>MsgStatus
   jsr PrintMsg
   ldx Status
   lda #0
   jsr LINPRT
   lda #13
   jsr CHROUT
+  ldx Changed
   lda Changed+1
   jsr LINPRT
   lda #<MsgChanged
   ldy #>MsgChanged
   jsr PrintMsg
   ldx #0
-  cpx Listed
   beq +
   stx Index
   lda ListHi,x
   jsr PrintHex
   ldx Index
   lda ListLo,x
   jsr PrintHex
   lda #'='
   jsr CHROUT
   ldx Index
   lda ListVal,x
   jsr PrintHex
   lda #13
   jsr CHROUT
   ldx Index
   inx
   bne -
+  rts

; X pages from page A on, every byte Y
Fill
   sta Ptr+1
   lda #0
   sta Ptr
   tya
   ldy #0
-  sta (Ptr),y
   iny
   bne -
   inc Ptr+1
   dex
   bne -
   rts

; X pages from page A on, against Y: counts the bytes that differ, lists the first MaxListed
Scan
   sta Ptr+1
   sty Expect
   lda #0
   sta Ptr
   ldy #0
-  lda (Ptr),y
   cmp Expect
   beq ++
   pha
   inc Changed
   bne +
   inc Changed+1
+  stx SaveX
   ldx Listed
   cpx #MaxListed
   pla
   bcs +
   sta ListVal,x
   tya
   sta ListLo,x
   lda Ptr+1
   sta ListHi,x
   inc Listed
+  ldx SaveX
++ iny
   bne -
   inc Ptr+1
   dex
   bne -
   rts

; a line of decimal digits from the keyboard into Num; carry set if it is empty, holds anything
; else, or is over 65535
ReadNum
   lda #0
   sta Num
   sta Num+1
   sta Digits
   sta Bad
-  jsr CHRIN
   cmp #13
   beq ++
   cmp #' '
   beq -
   sec
   sbc #'0'
   cmp #10
   bcs +
   jsr AddDigit
   inc Digits
   bne -
+  inc Bad                ; keep reading to the end of the line
   bne -
++ lda #13
   jsr CHROUT
   lda Bad
   bne +
   lda Digits
   beq +
   clc
   rts
+  sec
   rts

; Num = Num * 10 + A; Bad set on overflow
AddDigit
   sta Digit
   lda Num+1
   sta Temp+1
   lda Num
   sta Temp
   asl Num                ; *2
   rol Num+1
   bcs Over
   asl Num                ; *4
   rol Num+1
   bcs Over
   clc                    ; *5
   lda Num
   adc Temp
   sta Num
   lda Num+1
   adc Temp+1
   sta Num+1
   bcs Over
   asl Num                ; *10
   rol Num+1
   bcs Over
   clc
   lda Num
   adc Digit
   sta Num
   bcc +
   inc Num+1
   beq Over
+  rts
Over
   inc Bad
   rts

PrintHex
   pha
   lsr
   lsr
   lsr
   lsr
   jsr +
   pla
   and #$0f
+  cmp #10
   bcc +
   adc #'A' - '0' - 10 - 1   ; carry is set
+  adc #'0'
   jmp CHROUT

PrintMsg
   sta Ptr
   sty Ptr+1
   ldy #0
-  lda (Ptr),y
   beq +
   jsr CHROUT
   iny
   bne -
+  rts

MsgNoTR    !pet "no tr debug io at $de00: set the special io to debug", 13, 0
MsgFloat   !pet 13, "float us (1-65535)? ", 0
MsgDrive   !pet "drive us (0-65535)? ", 0
MsgResult  !pet 147, "float ", 0
MsgResult2 !pet " us, drive ", 0
MsgResult3 !pet " us, 10 s floating", 13, 0
MsgStatus  !pet "tr status ", 0
MsgChanged !pet " bytes changed", 13, 0

FloatuS  !word 0
DriveuS  !word 0
SaveD011 !byte 0
SaveD018 !byte 0
Status   !byte 0
Changed  !word 0
Listed   !byte 0
Index    !byte 0
Expect   !byte 0
SaveX    !byte 0
Digits   !byte 0
Digit    !byte 0
Bad      !byte 0
Temp     !word 0
ListLo   !fill MaxListed
ListHi   !fill MaxListed
ListVal  !fill MaxListed
