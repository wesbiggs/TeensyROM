; EmuBench: how fast the TR+ runs BASIC on the Teensy, in BasicAccel/BasicEmu.h.
;
; Launch it with the Special IO set to Debug: IOH_Debug answers $DEF0-$DEFF (see its "emulator
; benchmark"). Each run holds this C64 while the TR+ reads its BASIC and KERNAL ROMs by DMA,
; boots them on the Teensy, runs SinePlot.bas there to the end, and writes what it took to
; $C000, 32 bytes a run. Four runs: the emulator's code in flash, then in ITCM, each with the
; ROM's float routines emulated and then answered by BasicAccel/CbmFloat.h. Nothing of the run
; reaches this C64's screen; the bitmap's checksum is compared with what
; tools/basic-accel/emu_model.c draws on the same ROMs.

   !cpu 6510

CHROUT   = $ffd2
PLOT     = $fff0
LINPRT   = $bdcd       ; prints A (high) / X (low) as an unsigned decimal

FTCommand = $def0      ; W: command, R: status
FTRoutine = $def1
FTIdent   = $deff
CmdRoutine = 3
StBusy     = 1
StDone     = 2
BenchFirst = 6         ; FTRoutine: 6 to 9, in the order of the table's columns
Runs       = 4

Results  = $c000
; each run's 32 bytes, as IOH_Debug's struct FTBench lays them out
RStatus  = 0
RIrqH    = 1
RMs      = 2
RSpeed   = 4
RSpeedH  = 6
RMipsH   = 7
RMips    = 8
RHooks   = 10
RBitmap  = 12
RBasic   = 16
RKernal  = 18
RStopPc  = 20
RHookNs  = 22
RIrq     = 24
RIrqNs   = 26
RHookMs  = 28
; RStatus, as IOH_Debug's FTBenchStatuses numbers them; 2 is a JAM or undocumented opcode
BenchTimeLimit = 1
BenchNoMemory  = 3

; EmuBenchChecksum of SinePlot's bitmap, as emu_model.c draws it on BASIC 901226-01 and
; KERNAL 901227-03, natively or emulated, hooked or not
Expected = $f4b7cd00

Ptr      = $fb
Ptr2     = $fd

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

   ldx #32*Runs-1
   lda #$ff               ; a status no run writes
-  sta Results,x
   dex
   bpl -

   ldx #0
-  stx Run
   txa
   clc
   adc #BenchFirst
   sta FTRoutine
   lda #CmdRoutine
   sta FTCommand          ; held here until the run is done
   nop
   nop
--  lda FTCommand
   cmp #StBusy
   beq --
   ldx Run
   sta TRStatus,x
   inx
   cpx #Runs
   bne -

   lda #<MsgTitle
   ldy #>MsgTitle
   jsr PrintMsg
   lda #<MsgRoms
   ldy #>MsgRoms
   jsr PrintMsg
   lda Results+RBasic+1
   jsr PrintHex
   lda Results+RBasic
   jsr PrintHex
   lda #<MsgKernal
   ldy #>MsgKernal
   jsr PrintMsg
   lda Results+RKernal+1
   jsr PrintHex
   lda Results+RKernal
   jsr PrintHex

   lda #<MsgHeader
   ldy #>MsgHeader
   jsr PrintMsg
   ldx #0
--  stx Row
   lda RowLabelLo,x
   ldy RowLabelHi,x
   jsr PrintMsg
   lda #0
   sta Run
-  jsr RunOk
   bcc +
   jsr ToColumn
   jsr PrintCell
+  inc Run
   lda Run
   cmp #Runs
   bne -
   ldx Row
   inx
   cpx #Rows
   bne --

   lda #0
   sta Run
-  jsr Note
   inc Run
   lda Run
   cmp #Runs
   bne -
   lda #$0d
   jmp CHROUT

; Ptr to run Run's results; carry set if it ran to the end
RunOk
   lda Run
   asl
   asl
   asl
   asl
   asl
   clc
   adc #<Results
   sta Ptr
   lda #>Results
   sta Ptr+1
   ldx Run
   lda TRStatus,x
   cmp #StDone
   bne +
   ldy #RStatus
   lda (Ptr),y
   bne +
   sec
   rts
+  clc
   rts

; the cursor to run Run's column on this row
ToColumn
   sec
   jsr PLOT               ; X: the row
   ldy Run
   lda Columns,y
   tay
   clc
   jmp PLOT

PrintCell
   ldx Row
   lda RowField,x
   cmp #RBitmap
   beq ++
   tax
   jsr PrintValue
   ldx Row
   lda RowHundredths,x
   bmi +
   tax
   jmp PrintHundredths
+  rts
++ jsr BitmapOk
   bne +
   lda #<MsgOk
   ldy #>MsgOk
   jmp PrintMsg
+  lda #<MsgBad
   ldy #>MsgBad
   jmp PrintMsg

; Z set if this run's bitmap is the expected one
BitmapOk
   ldx #3
   ldy #RBitmap+3
-  lda (Ptr),y
   cmp ExpectedBytes,x
   bne +
   dey
   dex
   bpl -
   lda #0
+  rts

; under the table: why run Run did not finish, or what its bitmap was if not the expected one
Note
   jsr RunOk
   bcc NoteFailed
   jsr BitmapOk
   bne +
   rts
+  jsr NoteHead
   lda #<MsgDiffers
   ldy #>MsgDiffers
   jsr PrintMsg
   ldy #RBitmap+3
-  lda (Ptr),y
   jsr PrintHex
   dey
   cpy #RBitmap-1
   bne -
   rts

NoteFailed
   jsr NoteHead
   ldx Run
   lda TRStatus,x
   cmp #StDone
   beq +
   pha
   lda #<MsgTRStatus
   ldy #>MsgTRStatus
   jsr PrintMsg
   pla
   tax
   lda #0
   jmp LINPRT
+  ldy #RStatus
   lda (Ptr),y
   cmp #BenchNoMemory
   bne +
   lda #<MsgNoMemory
   ldy #>MsgNoMemory
   jmp PrintMsg
+  cmp #BenchTimeLimit
   bne +
   lda #<MsgTimeLimit
   ldy #>MsgTimeLimit
   bne ++
+  lda #<MsgStopped
   ldy #>MsgStopped
++ jsr PrintMsg
   ldy #RStopPc+1
   lda (Ptr),y
   jsr PrintHex
   ldy #RStopPc
   lda (Ptr),y
   jmp PrintHex

NoteHead
   ldx Run
   lda RunNameLo,x
   ldy RunNameHi,x
   jmp PrintMsg

; X: offset of a 16-bit value in this run's results
PrintValue
   txa
   tay
   iny
   lda (Ptr),y
   pha
   dey
   lda (Ptr),y
   tax
   pla
   jmp LINPRT

; X: offset of a byte of hundredths (0-99), printed as .NN
PrintHundredths
   txa
   tay
   lda #'.'
   jsr CHROUT
   lda (Ptr),y
   ldx #'0'-1
   sec
-  inx                    ; X: the tens digit
   sbc #10
   bcs -
   adc #10+'0'            ; carry clear: the units digit
   pha
   txa
   jsr CHROUT
   pla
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
   sta Ptr2
   sty Ptr2+1
   ldy #0
-  lda (Ptr2),y
   beq +
   jsr CHROUT
   iny
   bne -
+  rts

ExpectedBytes !byte <Expected, >Expected, <(Expected >> 16), >(Expected >> 16)

Columns  !byte 13, 20, 27, 34

; the table's rows: label, field, and its hundredths ($ff for none); RBitmap is checked, not printed
Rows = 9
RowLabelLo    !byte <LMs, <LSpeed, <LMips, <LHooks, <LHookNs, <LHookMs, <LIrq, <LIrqNs, <LBitmap
RowLabelHi    !byte >LMs, >LSpeed, >LMips, >LHooks, >LHookNs, >LHookMs, >LIrq, >LIrqNs, >LBitmap
RowField      !byte RMs, RSpeed, RMips, RHooks, RHookNs, RHookMs, RIrq, RIrqNs, RBitmap
RowHundredths !byte $ff, RSpeedH, RMipsH, $ff, $ff, $ff, RIrqH, $ff, $ff

LMs      !pet $0d, "run, ms", 0
LSpeed   !pet $0d, "x 1mhz 6502", 0
LMips    !pet $0d, "mips", 0
LHooks   !pet $0d, "hook calls", 0
LHookNs  !pet $0d, "ns a hook", 0
LHookMs  !pet $0d, "in hooks, ms", 0
LIrq     !pet $0d, "irq, %", 0
LIrqNs   !pet $0d, "ns an irq", 0
LBitmap  !pet $0d, "bitmap", 0

RunNameLo !byte <NFlash6502, <NFlashC, <NItcm6502, <NItcmC
RunNameHi !byte >NFlash6502, >NFlashC, >NItcm6502, >NItcmC
NFlash6502 !pet $0d, "flash, 6502:", 0
NFlashC    !pet $0d, "flash, c:", 0
NItcm6502  !pet $0d, "itcm, 6502:", 0
NItcmC     !pet $0d, "itcm, c:", 0

MsgNoTR    !pet $0d, "no emulator benchmark at $def0.", $0d
           !pet "launch this with the special io set to", $0d
           !pet "debug, on a teensyrom+.", $0d, 0
MsgRunning !pet $0d, "emulator benchmark: four runs of the", $0d
           !pet "sine plot on the teensy, up to a minute", $0d
           !pet "each...", $0d, 0
MsgTitle   !pet $93, "emulator benchmark, sineplot.bas", $0d, 0
MsgRoms    !pet "roms read: basic $", 0
MsgKernal  !pet " kernal $", 0
MsgHeader  !pet $0d, $0d, "code in      flash  flash  itcm   itcm"
           !pet $0d, "floats in    6502   c      6502   c", 0
MsgTRStatus !pet " tr status ", 0
MsgStopped !pet " stopped at $", 0
MsgTimeLimit !pet " time limit at $", 0
MsgNoMemory !pet " no memory for the emulator", 0
MsgOk      !pet "ok", 0
MsgBad     !pet "bad", 0
MsgDiffers !pet " bitmap $", 0

Run      !byte 0
Row      !byte 0
TRStatus !byte 0, 0, 0, 0
