; DMARaceTest: whether the cartridge can write a VIC register on every bus cycle by DMA, each on
; the cycle it was meant for, as a 6502 running on the Teensy would have to in order to race the
; beam. A 6510 manages one register store in four cycles at best.
;
; Launch it with the Special IO set to Debug (TR+ only): IOH_Debug's routine FTRaceRoutine + mode
; holds the C64 for 10 s, counts bus cycles from the cycle $D012 turns 250, and writes the mode's
; register on every cycle BA leaves to it:
;   1 border bars     $D020, display blanked, so no badlines: color = cycle & 15
;   2 background bars $D021 over a screen of spaces: the same bars, with BA's badlines in them
;   3 border checker  $D020, display blanked: black and white, alternating each cycle and line
;   4 reads only      no writes: the count and its checks alone, the control
; Then it prints what the TR counted: the frame's shape, the frames run, sync slips (frames whose
; $D012 check was off), late cycles (a Phi2 edge the loop missed), and the last frame's writes and
; the cycles BA took. The TR prints the same line on Serial.

   !cpu 6510

CHROUT   = $ffd2
GETIN    = $ffe4
LINPRT   = $bdcd       ; prints A (high) / X (low) as an unsigned decimal

FTCommand = $def0      ; W: command, R: status
FTRoutine = $def1
FTIdent   = $deff

CmdRoutine  = 3
StBusy      = 1
StDone      = 2
StNoRaster  = 8
RaceRoutine = 11       ; IOH_Debug's FTRaceRoutine
Modes       = 4
ModeBack    = 1        ; the one mode that leaves the display on
Results     = $c000    ; IOH_Debug's FTRaceResults, 16 bytes
ResultsLen  = 16
ResLines    = 2        ; offsets of the words in Results
NumFields   = 6

Ptr      = $fb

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
   beq Menu
   lda #<MsgNoTR
   ldy #>MsgNoTR
   jmp PrintMsg

Menu
   lda #<MsgMenu
   ldy #>MsgMenu
   jsr PrintMsg
-  jsr GETIN
   beq -
   cmp #$51               ; Q
   bne +
   rts
+  sec
   sbc #'1'
   cmp #Modes
   bcs -
   sta Mode

   ldx #ResultsLen - 1    ; nothing left over from a run that wrote none
   lda #0
-  sta Results,x
   dex
   bpl -

   lda $d011
   sta SaveD011
   lda $d015
   sta SaveD015
   lda $d020
   sta SaveD020
   lda $d021
   sta SaveD021
   lda #0                 ; sprites would take the bus for their fetches
   sta $d015
   lda #147               ; a screen of spaces, so the background is all that shows
   jsr CHROUT
   lda Mode
   cmp #ModeBack
   beq +
   cmp #Modes - 1
   beq +
   lda $d011              ; blanked from the next frame: no badlines, the border everywhere
   and #$ef
   sta $d011
+
   lda #RaceRoutine       ; the TR takes the bus on the command write and keeps it for the run
   clc
   adc Mode
   sta FTRoutine
   lda #CmdRoutine
   sta FTCommand
-  lda FTCommand
   cmp #StBusy
   beq -
   sta Status

   lda SaveD011
   sta $d011
   lda SaveD015
   sta $d015
   lda SaveD020
   sta $d020
   lda SaveD021
   sta $d021

   lda #<MsgMode
   ldy #>MsgMode
   jsr PrintMsg
   lda Mode
   asl
   tax
   lda ModeNames,x
   ldy ModeNames+1,x
   jsr PrintMsg
   lda Status
   cmp #StDone
   beq Fields
   cmp #StNoRaster
   bne +
   lda #<MsgNoRaster
   ldy #>MsgNoRaster
   jsr PrintMsg
   ldx Results+ResLines
   lda Results+ResLines+1
   jsr LINPRT
   lda #<MsgNoRaster2
   ldy #>MsgNoRaster2
   jsr PrintMsg
   jmp Wait
+  lda #<MsgStatus
   ldy #>MsgStatus
   jsr PrintMsg
   ldx Status
   lda #0
   jsr LINPRT
   lda #13
   jsr CHROUT

Fields
   lda #<MsgShape
   ldy #>MsgShape
   jsr PrintMsg
   ldx Results+ResLines
   lda Results+ResLines+1
   jsr LINPRT
   lda #<MsgBy
   ldy #>MsgBy
   jsr PrintMsg
   ldx Results+1
   lda #0
   jsr LINPRT
   lda #13
   jsr CHROUT
   lda #0
   sta Field
-  ldx Field
   lda FieldMsgLo,x
   ldy FieldMsgHi,x
   jsr PrintMsg
   ldx Field
   ldy FieldAt,x
   ldx Results,y
   lda Results+1,y
   jsr LINPRT
   lda #13
   jsr CHROUT
   inc Field
   lda Field
   cmp #NumFields
   bne -

Wait
   lda #<MsgKey
   ldy #>MsgKey
   jsr PrintMsg
-  jsr GETIN
   beq -
   jmp Menu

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

ModeNames  !word MsgBorderBars, MsgBackBars, MsgChecker, MsgReads
FieldAt    !byte 4, 6, 8, 12, 10, 14
FieldMsgLo !byte <MsgFrames, <MsgSlips, <MsgLate, <MsgWritten, <MsgSkipped, <MsgNs
FieldMsgHi !byte >MsgFrames, >MsgSlips, >MsgLate, >MsgWritten, >MsgSkipped, >MsgNs

MsgNoTR    !pet "no tr debug io at $de00: set the special io to debug", 13, 0
MsgMenu    !pet 147, "dma race test: one vic write a cycle", 13, 13
           !pet "1 border bars", 13
           !pet "2 background bars (badlines in them)", 13
           !pet "3 border checker", 13
           !pet "4 reads only (the control)", 13
           !pet "q quit", 13, 13
           !pet "each runs 10 s with the c64 held.", 13, 0
MsgMode    !pet 147, "mode: ", 0
MsgBorderBars !pet "border bars", 13, 0
MsgBackBars   !pet "background bars", 13, 0
MsgChecker    !pet "border checker", 13, 0
MsgReads      !pet "reads only", 13, 0
MsgNoRaster  !pet "no raster sync: ", 0
MsgNoRaster2 !pet " cycles a frame", 13, 0
MsgStatus  !pet "tr status ", 0
MsgShape   !pet "lines x cycles:  ", 0
MsgBy      !pet " x ", 0
MsgFrames  !pet "frames:          ", 0
MsgSlips   !pet "sync slips:      ", 0
MsgLate    !pet "late cycles:     ", 0
MsgWritten !pet "writes a frame:  ", 0
MsgSkipped !pet "ba cycles/frame: ", 0
MsgNs      !pet "ns a bus cycle:  ", 0
MsgKey     !pet 13, "any key for the menu", 0

Mode     !byte 0
Status   !byte 0
Field    !byte 0
SaveD011 !byte 0
SaveD015 !byte 0
SaveD020 !byte 0
SaveD021 !byte 0
