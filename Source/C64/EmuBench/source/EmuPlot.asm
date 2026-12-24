; EmuPlot: SinePlot.bas drawn on this C64's screen by the TR+ running BASIC on the Teensy.
;
; Launch it with the Special IO set to Debug. It asks IOH_Debug's emulator benchmark for its live
; run (routine 10): the TR+ holds this C64, boots the BASIC and KERNAL ROMs it reads from it on the
; Teensy, and runs the plot there, writing what it draws and the VIC registers it sets to this C64
; by DMA as it goes. When the 6510 gets its CPU back, the VIC is already showing the plot. A key
; puts the screen back as it was and prints how long the plot took.
;
; The live run writes the screen ($0400-$07E7), the bitmap ($2000-$3F3F), color RAM and the VIC's
; registers, and its results at $C080. This program stays clear of all of them.

   !cpu 6510

CHROUT   = $ffd2
GETIN    = $ffe4
LINPRT   = $bdcd       ; prints A (high) / X (low) as an unsigned decimal

FTCommand = $def0      ; W: command, R: status
FTRoutine = $def1
FTIdent   = $deff
CmdRoutine = 3
StBusy     = 1
StDone     = 2
RoutineLive = 10

Results  = $c080       ; IOH_Debug's struct FTBench for the live run
RStatus  = 0
RMs      = 2
RHooks   = 10
RStopPc  = 20
RFailed  = 30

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
   beq +
   lda #<MsgNoTR
   ldy #>MsgNoTR
   jmp PrintMsg
+  lda #<MsgRunning
   ldy #>MsgRunning
   jsr PrintMsg

   ldx #VicSaved-1
-  ldy VicRegs,x
   lda $d000,y
   sta Saved,x
   dex
   bpl -
   lda #$ff               ; a status no run writes
   sta Results+RStatus

   lda #RoutineLive
   sta FTRoutine
   lda #CmdRoutine
   sta FTCommand          ; held here until the plot is drawn
   nop
   nop
-  lda FTCommand
   cmp #StBusy
   beq -
   sta TRStatus
   cmp #StDone
   bne Restore            ; refused: nothing was drawn
   lda Results+RStatus
   bne Restore

-  jsr GETIN
   beq -

Restore
   ldx #VicSaved-1
-  ldy VicRegs,x
   lda Saved,x
   sta $d000,y
   dex
   bpl -
   lda #$93               ; clears the screen, and color RAM to the cursor's color
   jsr CHROUT

   lda TRStatus
   cmp #StDone
   beq +
   lda #<MsgTRStatus
   ldy #>MsgTRStatus
   jsr PrintMsg
   ldx TRStatus
   lda #0
   jmp LINPRT
+  lda Results+RStatus
   beq Report
   cmp #3
   bne +
   lda #<MsgNoMemory
   ldy #>MsgNoMemory
   jmp PrintMsg
+  cmp #1
   bne +
   lda #<MsgTimeLimit
   ldy #>MsgTimeLimit
   bne ++
+  lda #<MsgStopped
   ldy #>MsgStopped
++ jsr PrintMsg
   lda Results+RStopPc+1
   jsr PrintHex
   lda Results+RStopPc
   jmp PrintHex

Report
   lda #<MsgTime
   ldy #>MsgTime
   jsr PrintMsg
   ldx Results+RMs
   lda Results+RMs+1
   jsr LINPRT
   lda #<MsgHooks
   ldy #>MsgHooks
   jsr PrintMsg
   ldx Results+RHooks
   lda Results+RHooks+1
   jsr LINPRT
   lda Results+RFailed
   ora Results+RFailed+1
   beq +
   lda #<MsgFailed
   ldy #>MsgFailed
   jsr PrintMsg
   ldx Results+RFailed
   lda Results+RFailed+1
   jsr LINPRT
+  lda #$0d
   jmp CHROUT

PrintHex
   pha
   lsr
   lsr
   lsr
   lsr
   jsr PrintNibble
   pla
   and #$0f
PrintNibble
   cmp #10
   bcc +
   adc #6
+  adc #$30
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

; the VIC registers the KERNAL booting on the Teensy, and the plot, set: offsets from $D000
VicRegs  !byte $11, $16, $18, $20, $21
VicSaved = 5
Saved    !byte 0, 0, 0, 0, 0
TRStatus !byte 0

MsgNoTR    !pet $0d, "no emulator benchmark at $def0.", $0d
           !pet "launch this with the special io set to", $0d
           !pet "debug, on a teensyrom+.", $0d, 0
MsgRunning !pet $0d, "the sine plot, run on the teensy...", $0d, 0
MsgTRStatus !pet "tr status ", 0
MsgStopped !pet "stopped at $", 0
MsgTimeLimit !pet "time limit at $", 0
MsgNoMemory !pet "no memory for the emulator", 0
MsgTime    !pet "the sine plot on the teensy, run to", $0d
           !pet "done, ms ", 0
MsgHooks   !pet $0d, "float routines answered in c ", 0
MsgFailed  !pet $0d, "live writes that failed ", 0
