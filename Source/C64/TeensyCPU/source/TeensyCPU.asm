; TeensyCPU: RUN runs the program on the Teensy.
;
; "BASIC with TeensyCPU" in the TR+ menu launches this with the Special IO set to TeensyCPU, as
; loading and running it with that Special IO does: it puts a wedge in BASIC's statement loop (IGONE, $0308) and returns. From then on RUN, typed or in a program, hands
; this C64 to IOH_TeensyCPU: the TR+ holds it, runs BASIC and any machine code it reaches by
; SYS on the Teensy, fetching this C64's RAM a page at a time as it reads it, and writes back
; what the program changed. The 6510 takes over at READY, or at an instruction the Teensy does
; not run, with the registers the program left. With no TR+ answering, or if it refuses, RUN runs
; here as always. Loading and running this again takes the wedge out.
;
; Either way it clears BASIC's program, as NEW does, so lines typed next do not move this one's
; machine code from under its SYS line.
;
; After a run, $DEF2/$DEF3 hold its milliseconds, $DEF4/$DEF5 the pages it fetched and
; $DEF6/$DEF7 the DMA transfers that failed.
;
; The wedge and its mailbox live at $02A7-$02FF, which nothing in the ROMs uses. NEW, or loading
; another program, leaves them in place.

   !cpu 6510

IGONE    = $0308
GONE     = $a7e4       ; IGONE's ROM default: CHRGET, then the statement at $A7E7
GONE2    = $a7e7
CHRGET   = $0073
CHRGOT   = $0079
TokRun   = $8a
CHROUT   = $ffd2

TCpuCommand = $def0    ; W: command, R: status
TCpuIdent   = $deff
CmdRun     = 1
StBusy     = 1
StDone     = 2

WedgeAt  = $02a7
; IOH_TeensyCPU reads these at RUN, and writes the stack pointer the wedge's hand-back starts from:
; below the program's own stack, Y, X, A, then P and the PC for RTI
MbSP     = $02fe
MbPort   = $02ff

TXTTAB   = $0801
VARTAB   = $2d
ARYTAB   = $2f
STREND   = $31
FRETOP   = $33
MEMSIZ   = $37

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
   lda #0
   sta TXTTAB
   sta TXTTAB+1
   lda #<TXTTAB+2
   sta VARTAB
   sta ARYTAB
   sta STREND
   lda #>TXTTAB+2
   sta VARTAB+1
   sta ARYTAB+1
   sta STREND+1
   lda MEMSIZ
   sta FRETOP
   lda MEMSIZ+1
   sta FRETOP+1

   lda IGONE
   cmp #<WedgeAt
   bne Install
   lda IGONE+1
   cmp #>WedgeAt
   bne Install
   lda #<GONE
   sta IGONE
   lda #>GONE
   sta IGONE+1
   lda #<MsgOff
   ldy #>MsgOff
   jmp PrintMsg

Install
   ldx #WedgeEnd-WedgeCode-1
-  lda WedgeCode,x
   sta WedgeAt,x
   dex
   bpl -
   sei
   lda #<WedgeAt
   sta IGONE
   lda #>WedgeAt
   sta IGONE+1
   cli
   lda TCpuIdent
   cmp #'C'
   beq +
   lda #<MsgNoTR
   ldy #>MsgNoTR
   jmp PrintMsg
+  lda #<MsgOn
   ldy #>MsgOn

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

MsgOn    !pet $0d, "run runs on the teensy.", $0d, 0
MsgOff   !pet $0d, "run runs on this c64 again.", $0d, 0
MsgNoTR  !pet $0d, "wedge in, but no tr+ answers at $def0:", $0d
         !pet "set the special io to teensycpu. run", $0d
         !pet "runs here until it does.", $0d, 0

WedgeCode
!pseudopc WedgeAt {
   jsr CHRGET
   cmp #TokRun
   bne Native
   ldx TCpuIdent
   cpx #'C'
   bne Native
   tsx
   stx MbSP
   ldx $01
   stx MbPort
   php
   sei                    ; CIA1's IRQ is pending on release, and its frame would land on the hand-back's
   ldx #CmdRun
   stx TCpuCommand        ; held here until the Teensy hands back
   nop
   nop
-  ldx TCpuCommand
   cpx #StBusy
   beq -
   cpx #StDone
   beq +
   plp
   jmp Native
+
   ldx MbSP
   txs
   lda MbPort
   sta $01
   pla
   tay
   pla
   tax
   pla
   rti
Native
   jsr CHRGOT             ; CHRGET's A and flags again, for the statement
   jmp GONE2
   !if * > MbSP { !error "the wedge runs into its mailbox" }
}
WedgeEnd
