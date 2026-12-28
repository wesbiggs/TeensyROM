; Multicolor spirograph, three random designs a pass: spirograph3.bas in assembly. ACME:
;   acme -f cbm -o spirograph3-asm.prg spirograph3.asm
; LOAD and RUN. A key starts the next pass early; Q stops and shows the passes and their times.
; -DTEST=1 runs two passes and stops with 1 at $033C, for the TeensyROM host model.

!cpu 6502
!ifndef TEST { TEST = 0 }
MC = 1
!source "spiro_defs.a"

SEED    = $70       ; 2 bytes
J       = $72
PASSES  = $73       ; 2 bytes
TDRAW   = $75       ; 3 bytes
TLAST   = $78       ; 2 bytes
COLS    = $7a       ; 3 colors
; the pass's designs, 3 of each
DTYP    = $cb00
DRR     = $cb03
DSS     = $cb06
DDD     = $cb09
DANGLO  = $cb0c
DANGHI  = $cb0f
DKN     = $cb12

        * = $0801
        !word +, 10
        !byte $9e
        !text "2061"
        !byte 0
+       !word 0

start:
        jsr savezp
        jsr inittables
        lda $a2             ; seed: the jiffy clock and the raster, never 0
        eor $d012
        sta SEED
        lda $a1
        ora #1
        sta SEED+1
        lda #0
        sta $d020
        sta $d021
        sta PASSES
        sta PASSES+1
        sta TDRAW
        sta TDRAW+1
        sta TDRAW+2
        lda $d011
        ora #$20
        sta $d011
        lda $d018
        ora #8
        sta $d018
        lda $d016
        ora #$10
        sta $d016

pass:
        ; three different colors
-       jsr rnd11
        sta COLS
-       jsr rnd11
        cmp COLS
        beq -
        sta COLS+1
-       jsr rnd11
        cmp COLS
        beq -
        cmp COLS+1
        beq -
        sta COLS+2
        ldx #0
-       stx J
        jsr pick
        ldx J
        inx
        cpx #3
        bne -
        jsr clearbitmap
        lda #<$0400
        sta PTR
        lda #>$0400
        sta PTR+1
        lda COLS
        asl
        asl
        asl
        asl
        ora COLS+1
        jsr fill4
        lda #<$d800
        sta PTR
        lda #>$d800
        sta PTR+1
        lda COLS+2
        jsr fill4
        jsr readti
        ldx #2
-       lda T1,x
        sta T0,x
        dex
        bpl -
        ldx #0
-       stx J
        jsr loaddesign
        lda #0
        sta MD
        jsr setupcurve
        ldx J               ; pixel bits J+1 at each of the byte's four places
        inx
        txa
        sta PAT+3
        asl
        asl
        sta PAT+2
        asl
        asl
        sta PAT+1
        asl
        asl
        sta PAT
        jsr drawcurve
        ldx J
        inx
        cpx #3
        bne -
        jsr readti
        sec
        lda T1
        sbc T0
        sta TLAST
        lda T1+1
        sbc T0+1
        sta TLAST+1
        clc
        lda TDRAW
        adc TLAST
        sta TDRAW
        lda TDRAW+1
        adc TLAST+1
        sta TDRAW+1
        lda TDRAW+2
        adc #0
        sta TDRAW+2
        inc PASSES
        bne +
        inc PASSES+1
+
!if TEST {
        lda PASSES
        cmp #2
        beq finish
        jmp pass
} else {
        lda $a2             ; three seconds, or until a key; Q stops
        sta TMP2
-       jsr GETIN
        cmp #$51            ; Q
        beq finish
        cmp #0
        bne +
        lda $a2
        sec
        sbc TMP2
        cmp #180
        bcc -
+       jmp pass
}

finish:
        lda #$c8
        sta $d016
        lda #$1b
        sta $d011
        lda #$15
        sta $d018
        lda #6
        sta $d021
        lda #14
        sta $d020
        lda #147
        jsr CHROUT
        lda PASSES
        sta N24
        lda PASSES+1
        sta N24+1
        lda #0
        sta N24+2
        jsr printnum
        lda #<TXTPASSES
        ldy #>TXTPASSES
        jsr printstr
        ldx #2
-       lda TDRAW,x
        sta N24,x
        dex
        bpl -
        jsr printnum
        lda #<TXTDRAW
        ldy #>TXTDRAW
        jsr printstr
        lda #<TXTLAST
        ldy #>TXTLAST
        jsr printstr
        lda TLAST
        sta N24
        lda TLAST+1
        sta N24+1
        lda #0
        sta N24+2
        jsr printnum
        lda #<TXTJIF
        ldy #>TXTJIF
        jsr printstr
        lda #<TXTHEAD
        ldy #>TXTHEAD
        jsr printstr
        ldx #0
-       stx J
        lda DTYP,x
        beq +
        lda #'-'
        jsr CHROUT
+       lda #'1'
        jsr CHROUT
        jsr space
        ldx J
        lda DRR,x
        jsr printa
        jsr space
        ldx J
        lda DSS,x
        jsr printa
        jsr space
        ldx J
        lda DDD,x
        jsr printa
        jsr space
        ldx J               ; degrees: phase high byte * 360 / 256
        lda DANGHI,x
        sta MA
        lda #180
        sta MB
        jsr mul8
        lda M16
        asl
        lda M16+1
        rol
        sta N24
        lda #0
        rol
        sta N24+1
        lda #0
        sta N24+2
        jsr printnum
        jsr space
        ldx J
        lda DKN,x
        jsr printa
        jsr space
        ldx J
        lda COLS,x
        jsr printa
        lda #13
        jsr CHROUT
        ldx J
        inx
        cpx #3
        bne -
!if TEST {
        lda #1
        sta $033c
-       jmp -
}
        jsr restorezp
        rts

space:
        lda #' '
        jmp CHROUT

TXTPASSES !pet " passes, ", 0
TXTDRAW   !pet " jiffies drawing", 13, 0
TXTLAST   !pet "last pass ", 0
TXTJIF    !pet " jiffies", 13, 0
TXTHEAD   !pet "type ring wheel pen angle radius color", 13, 0

; A = a random byte
rnd:
        lda SEED+1          ; xorshift, 16-bit
        lsr
        lda SEED
        ror
        eor SEED+1
        sta SEED+1
        ror
        eor SEED
        sta SEED
        eor SEED+1
        sta SEED+1
        rts

; A * random / 256
rndto:
        sta MB
        jsr rnd
        sta MA
        jsr mul8
        lda M16+1
        rts

; one of the eleven colors that show on black
rnd11:
        lda #11
        jsr rndto
        tax
        lda COLORS,x
        rts
COLORS  !byte 1, 2, 3, 4, 5, 7, 8, 10, 13, 14, 15

; design J into TYP RR SS DD ANG KN
loaddesign:
        ldx J
        lda DTYP,x
        sta TYP
        lda DRR,x
        sta RR
        lda DSS,x
        sta SS
        lda DDD,x
        sta DD
        lda DANGLO,x
        sta ANG
        lda DANGHI,x
        sta ANG+1
        lda DKN,x
        sta KN
        rts

; design J at random, as spirograph3.bas picks it
pick:
        jsr rnd             ; epitrochoid about a third of the time
        cmp #90
        lda #0
        bcs +
        lda #1
+       sta TYP
        bne +
        lda #70             ; hypotrochoid: ring 50-119, wheel 12 to ring - 9
        jsr rndto
        clc
        adc #50
        sta RR
        sec
        sbc #20
        jsr rndto
        clc
        adc #12
        sta SS
        jmp ++
+       lda #50             ; epitrochoid: ring 30-79, wheel 10-49
        jsr rndto
        clc
        adc #30
        sta RR
        lda #40
        jsr rndto
        clc
        adc #10
        sta SS
++      jsr gcd             ; no more than 12 laps of the wheel, at least 3 points
        lda SS
        jsr divgg
        cmp #13
        bcs pick
        lda RR
        jsr divgg
        cmp #3
        bcc pick
        jsr rnd             ; pen: 0.3 to 1.3 of the wheel
        clc
        adc #77
        sta MB
        lda #0
        rol
        sta TMP
        lda SS
        sta MA
        jsr mul8
        lda TMP
        beq +
        clc                 ; the ninth bit: + SS * 256
        lda M16+1
        adc SS
        sta M16+1
+       lda M16+1
        sta DD
        jsr rnd
        sta ANG
        jsr rnd
        sta ANG+1
        lda #52             ; radius 63-114: 55% to 100% of the screen
        jsr rndto
        clc
        adc #63
        sta KN
        lda #0
        sta MD
        jsr setupcurve      ; at most about 5000 points, as the BASIC version
        lda WW+1
        cmp #>1274
        bcc +
        bne repick
        lda WW
        cmp #<1274
        bcc +
repick  jmp pick
+       ldx J
        lda TYP
        sta DTYP,x
        lda RR
        sta DRR,x
        lda SS
        sta DSS,x
        lda DD
        sta DDD,x
        lda ANG
        sta DANGLO,x
        lda ANG+1
        sta DANGHI,x
        lda KN
        sta DKN,x
        rts

!source "spiro_core.a"

!if * > $2000 { !error "the program runs into the bitmap at $2000" }
