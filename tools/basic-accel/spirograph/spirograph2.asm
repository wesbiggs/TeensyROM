; Hi-res spirograph gallery: spirograph2.bas in assembly. ACME:
;   acme -f cbm -o spirograph2-asm.prg spirograph2.asm
; LOAD and RUN as a BASIC program. Each design's drawing time is shown at the end, in jiffies.
; -DTEST=1 skips the pauses and stops at the end with 1 at $033C, for the TeensyROM host model.

!cpu 6502
!ifndef TEST { TEST = 0 }
MC = 0
!source "spiro_defs.a"

DP      = $70
NC      = $72
NCUR    = $7b
CI      = $73
NDES    = $74
TSTART  = $75       ; 3 bytes
TDRAW   = $78       ; 3 bytes
TIMELO  = $cb00
TIMEHI  = $cb20

        * = $0801
        !word +, 10
        !byte $9e
        !text "2061"
        !byte 0
+       !word 0

start:
        jsr savezp
        jsr inittables
        lda #0
        sta $d020
        lda $d011
        ora #$20
        sta $d011
        lda $d018
        ora #8
        sta $d018
        jsr readti
        ldx #2
-       lda T1,x
        sta TSTART,x
        lda #0
        sta TDRAW,x
        dex
        bpl -
        lda #0
        sta NDES
        lda #<DESIGNS
        sta DP
        lda #>DESIGNS
        sta DP+1

design:
        ldy #0
        lda (DP),y
        bne +
        jmp finish
+       sta NCUR
        iny
        lda (DP),y          ; color
        asl
        asl
        asl
        asl
        sta TMP
        jsr clearbitmap
        lda #<$0400
        sta PTR
        lda #>$0400
        sta PTR+1
        lda TMP
        jsr fill4
        ; M = the largest RM + DD of the design's curves, which share one scale
        lda #0
        sta MD
        lda #2
        sta CI
        lda NCUR
        sta NC
-       ldy CI
        lda (DP),y          ; type
        tax
        iny
        lda (DP),y          ; ring
        iny
        cpx #0
        bne +
        sec
        sbc (DP),y
        jmp ++
+       clc
        adc (DP),y
++      iny
        clc
        adc (DP),y          ; + pen
        cmp MD
        bcc +
        sta MD
+       lda CI
        clc
        adc #6
        sta CI
        dec NC
        bne -
        jsr readti
        ldx #2
-       lda T1,x
        sta T0,x
        dex
        bpl -
        lda #2
        sta CI
        lda NCUR
        sta NC
--      ldy CI
        ldx #0
-       lda (DP),y
        sta TYP,x
        iny
        inx
        cpx #6              ; TYP RR SS DD ANG ANG+1
        bne -
        lda #115
        sta KN
        jsr setupcurve
        jsr drawcurve
        lda CI
        clc
        adc #6
        sta CI
        dec NC
        bne --
        jsr readti          ; this design's time
        sec
        lda T1
        sbc T0
        sta TMP
        lda T1+1
        sbc T0+1
        ldx NDES
        sta TIMEHI,x
        lda TMP
        sta TIMELO,x
        clc
        adc TDRAW
        sta TDRAW
        lda TIMEHI,x
        adc TDRAW+1
        sta TDRAW+1
        lda TDRAW+2
        adc #0
        sta TDRAW+2
        inc NDES
        lda CI              ; the next design
        clc
        adc DP
        sta DP
        bcc +
        inc DP+1
+
!if TEST = 0 {
        lda $a2             ; three seconds, or until a key
        sta TMP2
-       jsr GETIN
        bne +
        lda $a2
        sec
        sbc TMP2
        cmp #180
        bcc -
+
}
        jmp design

finish:
        jsr readti
        lda #$1b
        sta $d011
        lda #$15
        sta $d018
        lda #14
        sta $d020
        lda #<TXTHEAD
        ldy #>TXTHEAD
        jsr printstr
        lda #0
        sta CI
-       lda CI
        cmp NDES
        beq +
        tax
        inx
        txa
        jsr printa
        lda #<TXTTAB
        ldy #>TXTTAB
        jsr printstr
        ldx CI
        lda TIMELO,x
        sta N24
        lda TIMEHI,x
        sta N24+1
        lda #0
        sta N24+2
        jsr printnum
        lda #13
        jsr CHROUT
        inc CI
        jmp -
+       lda #<TXTDRAW
        ldy #>TXTDRAW
        jsr printstr
        ldx #2
-       lda TDRAW,x
        sta N24,x
        dex
        bpl -
        jsr printnum
        lda #<TXTJIF
        ldy #>TXTJIF
        jsr printstr
        lda #<TXTTOTAL
        ldy #>TXTTOTAL
        jsr printstr
        sec
        lda T1
        sbc TSTART
        sta N24
        lda T1+1
        sbc TSTART+1
        sta N24+1
        lda T1+2
        sbc TSTART+2
        sta N24+2
        jsr printnum
        lda #<TXTJIF
        ldy #>TXTJIF
        jsr printstr
!if TEST {
        lda #1
        sta $033c
-       jmp -
}
        jsr restorezp
        rts

TXTHEAD  !byte 147
         !pet "design   jiffies", 13, 0
TXTTAB   !pet "         ", 0
TXTDRAW  !pet "drawing ", 0
TXTTOTAL !pet "total ", 0
TXTJIF   !pet " jiffies", 13, 0

!source "spiro_core.a"

; per design: curves, color; per curve: type (0 hypotrochoid, 1 epitrochoid), ring, wheel, pen,
; rotation as a 16-bit phase
DESIGNS
        !byte 1, 1,   0, 55, 33, 45 : !word 0
        !byte 1, 7,   0, 96, 36, 30 : !word 0
        !byte 1, 3,   1, 60, 20, 30 : !word 0
        !byte 1, 2,   0, 84, 60, 72 : !word 0
        !byte 2, 5,   0, 75, 30, 62 : !word 0
        !byte         0, 75, 30, 62 : !word 6554     ; 36 degrees
        !byte 1, 10,  1, 48, 18, 40 : !word 0
        !byte 1, 12,  1, 50, 30, 50 : !word 0
        !byte 3, 15,  1, 63, 21, 21 : !word 0
        !byte         1, 63, 21, 42 : !word 0
        !byte         1, 63, 21, 63 : !word 0
        !byte 3, 7,   0, 120, 45, 25 : !word 0
        !byte         0, 120, 45, 55 : !word 0
        !byte         0, 120, 45, 85 : !word 0
        !byte 2, 13,  0, 90, 35, 60 : !word 0
        !byte         0, 90, 35, 30 : !word 0
        !byte 1, 4,   0, 105, 40, 70 : !word 0
        !byte 1, 14,  0, 100, 64, 52 : !word 0
        !byte 0

!if * > $2000 { !error "the program runs into the bitmap at $2000" }
