; Hi-res spirograph gallery, each design turned through 360 degrees a degree a frame, drawn into
; one bitmap while the other is shown. ACME:
;   acme -f cbm -o spirorotate2.prg spirorotate2.asm
; LOAD and RUN. A key moves on to the next design; at the end each design's frames, jiffies and
; frames per second are shown.
; -DTEST=1 runs without keys and stops with 1 at $033C, for the TeensyROM host model;
; -DFRAMES=n turns each design n degrees instead of 360.

!cpu 6502
!ifndef TEST { TEST = 0 }
!ifndef FRAMES { FRAMES = 360 }
MC = 0
DBUF = 1
!source "spiro_defs.a"

PLOT    = $fff0

DP      = $70
NC      = $72
NCUR    = $73
CI      = $74
NDES    = $75
FRLO    = $cb00     ; each design's frames and jiffies
FRHI    = $cb10
JLO     = $cb20
JMI     = $cb30
JHI     = $cb40
TFR     = $cb50     ; 2 bytes
TJ      = $cb52     ; 3 bytes

        * = $0801
        !word +, 10
        !byte $9e
        !text "2061"
        !byte 0
+       !word 0

start:
        jsr savezp
        jsr inittables
        lda #1
        jsr setspeed
        lda #0
        sta $d020
        sta NDES
        ldx #4
-       sta TFR,x
        dex
        bpl -
        lda #$3b
        sta $d011
        lda #$18
        sta $d018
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
        jsr fillscreens
        jsr animinit
        ; MD = the largest RM + DD of the design's curves, which share one scale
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
        lda #0
        sta ACC
        sta ACC+1
        sta ACC+2
        sta FR
        sta FR+1
        jsr readti
        ldx #2
-       lda T1,x
        sta T0,x
        dex
        bpl -

frame:
        jsr beginframe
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
        jsr addrot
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
        jsr endframe
        lda FR
        cmp #<FRAMES
        bne +
        lda FR+1
        cmp #>FRAMES
        beq design_done
+
!if TEST = 0 {
        jsr GETIN
        bne design_done
}
        jmp frame

design_done:
        jsr readti
        ldx NDES
        lda FR
        sta FRLO,x
        clc
        adc TFR
        sta TFR
        lda FR+1
        sta FRHI,x
        adc TFR+1
        sta TFR+1
        sec
        lda T1
        sbc T0
        sta JLO,x
        lda T1+1
        sbc T0+1
        sta JMI,x
        lda T1+2
        sbc T0+2
        sta JHI,x
        clc
        lda JLO,x
        adc TJ
        sta TJ
        lda JMI,x
        adc TJ+1
        sta TJ+1
        lda JHI,x
        adc TJ+2
        sta TJ+2
        inc NDES
        lda CI              ; the next design
        clc
        adc DP
        sta DP
        bcc +
        inc DP+1
+       jmp design

finish:
        jsr animdone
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
        ldx CI
        lda FRLO,x
        sta FR
        lda FRHI,x
        sta FR+1
        lda JLO,x
        sta D24
        lda JMI,x
        sta D24+1
        lda JHI,x
        sta D24+2
        jsr printrow
        inc CI
        jmp -
+       lda #<TXTALL
        ldy #>TXTALL
        jsr printstr
        lda TFR
        sta FR
        lda TFR+1
        sta FR+1
        ldx #2
-       lda TJ,x
        sta D24,x
        dex
        bpl -
        jsr printrow
!if TEST {
        lda #1
        sta $033c
-       jmp -
}
        jsr restorezp
        rts

; FR and D24 in the frames, jiffies and fps columns
printrow:
        lda #7
        jsr tabto
        lda FR
        sta N24
        lda FR+1
        sta N24+1
        lda #0
        sta N24+2
        jsr printnum
        lda #14
        jsr tabto
        ldx #2
-       lda D24,x
        sta N24,x
        dex
        bpl -
        jsr printnum
        lda #23
        jsr tabto
        jsr printfps
        lda #13
        jmp CHROUT

; the cursor to column A of its row
tabto:
        pha
        sec
        jsr PLOT
        pla
        tay
        clc
        jmp PLOT

TXTHEAD  !byte 147
         !pet "design frames jiffies  frames/s", 13, 0
TXTALL   !pet "all", 0

!source "spiro_core.a"
!source "spiro_anim.a"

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
