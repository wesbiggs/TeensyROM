; spirorotate3 with an REU: each pass draws its three multicolor designs turning together once, a
; frame at a time, stashing every frame in the REU until the picture is back where it started,
; then plays the stored frames round and round by REU transfer instead of drawing them. ACME:
;   acme -f cbm -o spirorotate3reu.prg spirorotate3reu.asm
; LOAD and RUN with an REU (on the TR+: Multi IO with the REU, and with TeensyCPU and TDrive KERNAL
; beside it to run it on TeensyCPU).
;
; Where the picture repeats: a design with a ring of R and a wheel of S has R / gcd(R, S) points,
; so it looks the same every 360 / that many degrees, and the three together every 360 / g, g the
; gcd of their point counts. Turning d degrees a frame, the loop is the fewest frames whose turn
; is a whole number of those periods: 360 / gcd(360, d * g). The program works that out rather
; than comparing frames, because a design turned by one of its own periods lands its points
; between the old ones, so the two frames differ by a few pixels and would never compare equal.
; Where the REU cannot hold the loop, the pass picks designs that share enough points (all a
; multiple of 3, 4, 5...) for its loop to fit; if none would, it plays the frames it has and
; jumps back.
;
; A frame stores only the 32 columns from column 4 that a design can reach, 6400 bytes, as 25
; transfers of 256. Screen and color RAM stay as the pass set them.
;
; + and - change the turn a frame and start the next pass; another key starts the next pass early;
; Q stops and shows the figures. The REU's contents are lost.
; A pass is the build, then 15 seconds of playback by the jiffy clock.
; -DTEST=1 runs two passes without keys and stops with 1 at $033C, the figures at $0340 (see the
; end); -DSECONDS=n plays n seconds a pass; -DSPEED=n starts at n degrees a frame; -DNOSYNC=1 shows
; each played frame without waiting for the bottom of the screen, to time the transfers alone.

!cpu 6502
!ifndef TEST { TEST = 0 }
!ifndef SECONDS { SECONDS = 15 }
PASSJIF = SECONDS * 60
!ifndef SPEED { SPEED = 1 }
!ifndef NOSYNC { NOSYNC = 0 }
MC = 1
DBUF = 1
!source "spiro_defs.a"

SEED    = $70       ; 2 bytes
J       = $72
PASSES  = $73       ; 2 bytes
TJ      = $75       ; 3 bytes, playback jiffies, all passes
TFR     = $78       ; 2 bytes, played frames, all passes
COLS    = $7a       ; 3 colors
QUIT    = $7d
NEXT    = $7e       ; a key ended the pass early
; the pass's designs, 3 of each
DTYP    = $cb00
DRR     = $cb03
DSS     = $cb06
DDD     = $cb09
DANGLO  = $cb0c
DANGHI  = $cb0f
DKN     = $cb12
DN      = $cb15     ; points: ring / gcd(ring, wheel)
; the REU's part
BANKS   = $cb40     ; 2 bytes: its size in 64K banks
CAPF    = $cb42     ; 2 bytes: frames it holds, at most 360
NF      = $cb44     ; 2 bytes: frames in the loop
FIX     = $cb46     ; 2 bytes: the frame being stored or played
RP      = $cb48     ; 2 bytes: its REU page (256 bytes), FIX * 25
SYM     = $cb4a     ; the points every design shares a multiple of
FULL    = $cb4b     ; 1: the loop did not fit
GD      = $cb4c     ; the gcd of the designs' points
BJ      = $cb4d     ; 3 bytes, build jiffies, all passes
BF      = $cb50     ; 2 bytes, built frames, all passes
XCMD    = $cb52
BASEHI  = $cb53
PROBE   = $cb54
STEPD   = $cb55     ; 2 bytes: (degrees a frame * GD) mod 360
ACCD    = $cb57     ; 2 bytes
CNTF    = $cb59     ; 2 bytes

REUSTAT = $df00
REUCMD  = $df01
REUC64  = $df02
REUADR  = $df04
REULEN  = $df07
REUIRQ  = $df09
REUACR  = $df0a
STASH   = $90       ; execute now, C64 to REU
FETCH   = $91       ; REU to C64

CROPCOL = 4         ; the first column stored
FRPAGES = 25        ; pages a frame

        * = $0801
        !word +, 10
        !byte $9e
        !text "2061"
        !byte 0
+       !word 0

start:
        jsr savezp
        jsr reuprobe
        lda BANKS
        ora BANKS+1
        bne +
        lda #<TXTNOREU
        ldy #>TXTNOREU
        jsr printstr
        jmp restorezp
+       jsr inittables
        lda #SPEED
        jsr setspeed
        lda $a2             ; seed: the jiffy clock and the raster, never 0
        eor $d012
        sta SEED
        lda $a1
        ora #1
        sta SEED+1
        lda #0
        sta $d020
        sta $d021
        sta QUIT
        ldx #9
-       sta PASSES,x        ; PASSES TJ TFR COLS NEXT: all 0
        dex
        bpl -
!if TEST {
        sta OUTSIDE
}
        ldx #4
-       sta BJ,x            ; BJ BF
        dex
        bpl -
        lda #$3b
        sta $d011
        lda #$18
        sta $d018
        lda $d016
        ora #$10
        sta $d016

pass:
        lda #0
        sta NEXT
        jsr choosesym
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
        jsr looplen
        lda COLS
        asl
        asl
        asl
        asl
        ora COLS+1
        jsr fillscreens
        lda #<$d800
        sta PTR
        lda #>$d800
        sta PTR+1
        lda COLS+2
        jsr fill4
        jsr animinit
        lda #0
        sta ACC
        sta ACC+1
        sta ACC+2
        sta FR
        sta FR+1
        sta FIX
        sta FIX+1
        sta RP
        sta RP+1
        jsr readti
        jsr markt0

; ---- the build: draw each frame once, stash it, show it ----
bframe:
        jsr beginframe
        ldx #0
-       stx J
        jsr loaddesign
        jsr addrot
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
        lda BUFOR           ; the buffer just drawn: $2000 or $6000
        clc
        adc #$20
        sta BASEHI
!if TEST {
        jsr cropcheck
}
        lda #STASH
        jsr xframe
        jsr endframe
        jsr nextfix
        bcs builtall
!if TEST = 0 {
        jsr keys
        lda NEXT
        bne bdone
}
        jmp bframe

builtall:
        jsr bdone1
        jmp play
bdone:                      ; a key cut the build short
        jsr bdone1
        jmp passdone

; the build's frames and time into BF and BJ
bdone1:
        jsr elapsed         ; TMP TMP2 X: jiffies since T0
        clc
        lda BJ
        adc TMP
        sta BJ
        lda BJ+1
        adc TMP2
        sta BJ+1
        txa
        adc BJ+2
        sta BJ+2
        clc
        lda BF
        adc FR
        sta BF
        lda BF+1
        adc FR+1
        sta BF+1
        rts

; ---- the playback: fetch each frame into the hidden buffer and show it ----
play:
        lda #0
        sta FR
        sta FR+1
        sta FIX
        sta FIX+1
        sta RP
        sta RP+1
        jsr readti
        jsr markt0
pframe:
        lda VIS             ; hidden: $6000 while $2000 shows, and the other way
        beq +
        lda #$20
        bne ++
+       lda #$60
++      sta BASEHI
        lda #FETCH
        jsr xframe
        lda VIS
        eor #1
        sta VIS
!if NOSYNC = 0 {
-       lda $d011           ; past line 255, wait for the next frame
        bmi -
-       lda $d012
        cmp #251
        bcc -
}
        jsr show
        inc FR
        bne +
        inc FR+1
+       jsr nextfix
        bcc +
        lda #0              ; round again
        sta FIX
        sta FIX+1
        sta RP
        sta RP+1
+       jsr elapsed         ; the pass's playback over?
        lda TMP
        cpx #0
        bne passdone
        cmp #<PASSJIF
        lda TMP2
        sbc #>PASSJIF
        bcs passdone
!if TEST = 0 {
        jsr keys
        lda NEXT
        bne passdone
}
        jmp pframe

passdone:
        jsr elapsed         ; playback time and frames into TJ, TFR (none if the build was cut short)
        lda NEXT
        beq +
        lda FIX             ; still building: count no playback
        ora FIX+1
        beq ++
        lda #0
        sta FR
        sta FR+1
        sta TMP
        sta TMP2
        tax
        beq ++
+
++      clc
        lda TJ
        adc TMP
        sta TJ
        lda TJ+1
        adc TMP2
        sta TJ+1
        txa
        adc TJ+2
        sta TJ+2
        clc
        lda TFR
        adc FR
        sta TFR
        lda TFR+1
        adc FR+1
        sta TFR+1
        inc PASSES
        bne +
        inc PASSES+1
+
!if TEST {
        lda PASSES
        cmp #2
} else {
        lda QUIT
        cmp #1
}
        bne +
        jmp finish
+       jmp pass

; FIX and RP on a frame; carry set once FIX reaches NF
nextfix:
        inc FIX
        bne +
        inc FIX+1
+       clc
        lda RP
        adc #FRPAGES
        sta RP
        bcc +
        inc RP+1
+       lda FIX
        cmp NF
        bne +
        lda FIX+1
        cmp NF+1
        bne +
        sec
        rts
+       clc
        rts

; T0 = T1
markt0:
        ldx #2
-       lda T1,x
        sta T0,x
        dex
        bpl -
        rts

; TMP, TMP2, X = jiffies from T0 to now
elapsed:
        jsr readti
        sec
        lda T1
        sbc T0
        sta TMP
        lda T1+1
        sbc T0+1
        sta TMP2
        lda T1+2
        sbc T0+2
        tax
        rts

!if TEST = 0 {
; one key, if any: + and - set the turn and end the pass, Q ends the run, another ends the pass
keys:
        jsr GETIN
        beq +++
        cmp #'+'
        bne +
        lda SPD
        cmp #9
        beq +++
        clc
        adc #1
        jsr setspeed
        jmp ++
+       cmp #'-'
        bne +
        lda SPD
        cmp #-9 & $ff
        beq +++
        sec
        sbc #1
        jsr setspeed
        jmp ++
+       cmp #$51            ; Q
        bne ++
        inc QUIT
++      lda #1
        sta NEXT
+++     rts
}

; ---- the REU ----

; One frame between the buffer at BASEHI * 256 and REU page RP: A = STASH or FETCH. Each of the 25
; character rows keeps columns CROPCOL to CROPCOL + 31, 256 bytes, at the frame's page + the row.
xframe:
        sta XCMD
        lda #0
        sta REUIRQ
        sta REUACR
        ldx #0
-       lda ROWOFLO,x
        sta REUC64
        lda ROWOFHI,x
        clc
        adc BASEHI
        sta REUC64+1
        lda #0
        sta REUADR
        txa
        clc
        adc RP
        sta REUADR+1
        lda RP+1
        adc #0
        sta REUADR+2
        lda #0
        sta REULEN
        lda #1
        sta REULEN+1
        lda XCMD
        sta REUCMD
        inx
        cpx #25
        bne -
        rts

ROWOFLO !for r, 0, 24 { !byte <(r * 320 + CROPCOL * 8) }
ROWOFHI !for r, 0, 24 { !byte >(r * 320 + CROPCOL * 8) }

; one byte between PROBE and offset 0 of REU bank X: A = STASH or FETCH
reubyte:
        pha
        lda #<PROBE
        sta REUC64
        lda #>PROBE
        sta REUC64+1
        lda #0
        sta REUADR
        sta REUADR+1
        stx REUADR+2
        lda #1
        sta REULEN
        lda #0
        sta REULEN+1
        sta REUIRQ
        sta REUACR
        pla
        sta REUCMD
        rts

; BANKS = the REU's size in 64K banks, 0 for none. Its bank register wraps at its size, so each
; bank's first byte is written its number from the top down, and the first that reads back wrong is
; the size.
reuprobe:
        lda #0
        sta BANKS
        sta BANKS+1
        lda #$55            ; registers that keep what is written
        sta REUC64
        lda #$aa
        sta REUC64+1
        lda REUC64
        cmp #$55
        bne +++
        lda REUC64+1
        cmp #$aa
        bne +++
        ldx #255
-       stx PROBE
        lda #STASH
        jsr reubyte
        dex
        cpx #255
        bne -
        ldx #0
-       lda #FETCH
        jsr reubyte
        cpx PROBE
        bne +
        inx
        bne -
        inc BANKS+1         ; all 256: 16M
        rts
+       stx BANKS
+++     rts

; SYM: the smallest multiple of points the designs must share for the loop to fit, 1 if they need
; not; CAPF first, the frames the REU holds (25 pages each), at most 360
choosesym:
        lda BANKS+1
        bne +
        lda BANKS
        cmp #36             ; 36 banks = 9216 pages: 360 frames
        bcc ++
+       lda #<360
        sta CAPF
        lda #>360
        sta CAPF+1
        jmp +++
++      sta NUM+1           ; BANKS * 256 pages / 25
        lda #0
        sta NUM
        lda #FRPAGES
        sta DEN
        jsr div16
        lda NUM
        sta CAPF
        lda NUM+1
        sta CAPF+1
+++     lda #1
        sta SYM
-       lda SYM
        jsr framesfor
        lda CAPF+1          ; CNTF <= CAPF: it fits
        cmp CNTF+1
        bne +
        lda CAPF
        cmp CNTF
+       bcs ++
        inc SYM
        lda SYM
        cmp #25
        bne -
        lda #1              ; none up to 24 does: any designs, and the loop is cut short
        sta SYM
++      rts

; CNTF = frames until a turn of |SPD| * A degrees a frame is a whole number of turns
framesfor:
        sta MA
        lda SPD
        bpl +
        eor #$ff
        clc
        adc #1
+       sta MB
        jsr mul8            ; at most 9 * 255
        lda M16             ; STEPD = that mod 360
        sta STEPD
        lda M16+1
        sta STEPD+1
-       lda STEPD+1
        cmp #>360
        bcc +
        bne ++
        lda STEPD
        cmp #<360
        bcc +
++      sec
        lda STEPD
        sbc #<360
        sta STEPD
        lda STEPD+1
        sbc #>360
        sta STEPD+1
        jmp -
+       lda #0
        sta ACCD
        sta ACCD+1
        sta CNTF
        sta CNTF+1
-       inc CNTF
        bne +
        inc CNTF+1
+       clc                 ; ACCD = (ACCD + STEPD) mod 360
        lda ACCD
        adc STEPD
        sta ACCD
        lda ACCD+1
        adc STEPD+1
        sta ACCD+1
        cmp #>360
        bcc +
        bne ++
        lda ACCD
        cmp #<360
        bcc +
++      sec
        lda ACCD
        sbc #<360
        sta ACCD
        lda ACCD+1
        sbc #>360
        sta ACCD+1
+       lda ACCD
        ora ACCD+1
        bne -
        rts

; GD = the gcd of the designs' points, NF = the loop's frames, FULL if the REU cannot hold them
looplen:
        lda DN
        sta RR
        lda DN+1
        sta SS
        jsr gcd
        lda GG
        sta RR
        lda DN+2
        sta SS
        jsr gcd
        lda GG
        sta GD
        jsr framesfor
        lda CNTF
        sta NF
        lda CNTF+1
        sta NF+1
        lda #0
        sta FULL
        lda CAPF+1          ; NF > CAPF: as many as fit
        cmp NF+1
        bne +
        lda CAPF
        cmp NF
+       bcs +
        lda CAPF
        sta NF
        lda CAPF+1
        sta NF+1
        inc FULL
+       rts

finish:
        jsr animdone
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
        lda PASSES          ; n passes, REU n K
        sta N24
        lda PASSES+1
        sta N24+1
        lda #0
        sta N24+2
        jsr printnum
        lda #<TXTPASSES
        ldy #>TXTPASSES
        jsr printstr
        lda #0              ; KB = BANKS * 64
        sta N24
        lda BANKS
        sta N24+1
        lda BANKS+1
        sta N24+2
        ldx #2
-       lsr N24+2
        ror N24+1
        ror N24
        dex
        bne -
        jsr printnum
        lda #<TXTREU
        ldy #>TXTREU
        jsr printstr
        lda BF              ; built
        sta FR
        sta N24
        lda BF+1
        sta FR+1
        sta N24+1
        lda #0
        sta N24+2
        jsr printnum
        lda #<TXTBUILT
        ldy #>TXTBUILT
        jsr printstr
        ldx #2
-       lda BJ,x
        sta N24,x
        sta D24,x
        dex
        bpl -
        jsr printnum
        lda #<TXTJIF
        ldy #>TXTJIF
        jsr printstr
        jsr printfps
        lda #<TXTFPS
        ldy #>TXTFPS
        jsr printstr
        lda TFR             ; played
        sta FR
        sta N24
        lda TFR+1
        sta FR+1
        sta N24+1
        lda #0
        sta N24+2
        jsr printnum
        lda #<TXTPLAYED
        ldy #>TXTPLAYED
        jsr printstr
        ldx #2
-       lda TJ,x
        sta N24,x
        sta D24,x
        dex
        bpl -
        jsr printnum
        lda #<TXTJIF
        ldy #>TXTJIF
        jsr printstr
        jsr printfps
        lda #<TXTFPS
        ldy #>TXTFPS
        jsr printstr
        lda #<TXTTURN
        ldy #>TXTTURN
        jsr printstr
        lda SPD
        bpl +
        lda #'-'
        jsr CHROUT
        lda SPD
        eor #$ff
        clc
        adc #1
+       jsr printa
        lda #<TXTSPD
        ldy #>TXTSPD
        jsr printstr
        lda NF              ; last pass: n frames a loop
        sta N24
        lda NF+1
        sta N24+1
        lda #0
        sta N24+2
        jsr printnum
        lda #<TXTLOOP
        ldy #>TXTLOOP
        jsr printstr
        lda FULL
        beq +
        lda #<TXTFULL
        ldy #>TXTFULL
        jsr printstr
+       lda #<TXTSHARE
        ldy #>TXTSHARE
        jsr printstr
        lda GD
        jsr printa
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
        ldx J
        lda DN,x
        jsr printa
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
        ldx #1              ; $0340: BF(2) BJ(3) TFR(2) TJ(3) NF(2); $034C: GD BANKS(2) FULL SYM
-       lda BF,x
        sta $0340,x
        dex
        bpl -
        ldx #2
-       lda BJ,x
        sta $0342,x
        lda TJ,x
        sta $0347,x
        dex
        bpl -
        lda TFR
        sta $0345
        lda TFR+1
        sta $0346
        lda NF
        sta $034a
        lda NF+1
        sta $034b
        lda GD
        sta $034c
        lda BANKS
        sta $034d
        lda BANKS+1
        sta $034e
        lda FULL
        sta $034f
        lda SYM
        sta $0350
        lda OUTSIDE
        sta $0351
        sta N24
        lda #0
        sta N24+1
        sta N24+2
        jsr printnum
        lda #<TXTOUT
        ldy #>TXTOUT
        jsr printstr
        lda #1
        sta $033c
testdone:
        jmp testdone
}
        jsr restorezp
        rts

TXTOUT    !pet " bytes outside the stored columns", 0
TXTNOREU  !pet "no reu found", 13, 0
TXTPASSES !pet " passes, reu ", 0
TXTREU    !pet "k", 13, "built ", 0
TXTBUILT  !pet " frames in ", 0
TXTPLAYED !pet " frames in ", 0
TXTJIF    !pet " jiffies, ", 0
TXTFPS    !pet " frames/s", 13, 0
TXTTURN   !pet "turning ", 0
TXTSPD    !pet " degrees a frame", 13, 13, "last pass: ", 0
TXTLOOP   !pet " frames a loop", 0
TXTFULL   !pet " (reu full)", 0
TXTSHARE  !pet 13, "points in common ", 0
space:
        lda #' '
        jmp CHROUT

TXTHEAD   !pet 13, "type ring wheel pen points radius color", 13, 0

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

; design J at random, as spirograph3.bas picks it, with points a multiple of SYM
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
        ldx J
        sta DN,x
-       cmp SYM             ; points mod SYM = 0
        bcc +
        sbc SYM
        jmp -
+       cmp #0
        beq +
        jmp pick
+       jsr rnd             ; pen: 0.3 to 1.3 of the wheel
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

!if TEST {
; OUTSIDE += 1 for each byte the frame at BASEHI * 256 set outside the stored columns
OUTSIDE = $cb5b
cropcheck:
        lda #0
        sta PTR
        lda BASEHI
        sta PTR+1
        ldx #25
--      ldy #0
-       lda (PTR),y         ; columns 0-3: bytes 0-31 of the row
        beq +
        inc OUTSIDE
+       iny
        cpy #CROPCOL * 8
        bne -
        inc PTR+1           ; columns 36-39: the row's bytes 288-319, 32-63 past the next page
        ldy #32
-       lda (PTR),y
        beq +
        inc OUTSIDE
+       iny
        cpy #64
        bne -
        clc                 ; next row: + 320 - 256
        lda PTR
        adc #64
        sta PTR
        bcc +
        inc PTR+1
+       dex
        bne --
        rts
}

!source "spiro_core.a"
!source "spiro_anim.a"

!if * > $2000 { !error "the program runs into the bitmap at $2000" }
