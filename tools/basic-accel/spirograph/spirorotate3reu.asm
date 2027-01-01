; spirorotate3 with an REU: each pass's three multicolor designs turn together once, a frame at a
; time, and every frame goes into the REU until the picture is back where it started; then the
; stored frames play round and round by REU transfer, and while they play the next pass's designs
; are drawn and stored the same way, between the played frames. ACME:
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
; transfers of 256. The REU, whatever its size up to 16M, is a ring of frame slots from page 1
; (byte 0 stays 0, for clearing): each pass's frames follow the last pass's. The next pass is drawn
; into a third bitmap, in the RAM under BASIC at $A000, and stored as long as the slots the playing
; pass does not use hold it; where they run out, it waits for the playing pass's time to end, then
; finishes the rest on screen, each frame shown as it is stored, as the first pass is. Otherwise
; the playing pass goes on until the next is ready. The drawing hands over to the playback every
; two points (POLLHOOK in spiro_core.a): it fetches the next frame into the hidden buffer, and
; shows it from line 251 on.
;
; + and - change the turn a frame and start the next pass again at the new turn; another key ends
; the playing pass once the next is ready; Q stops and shows the figures. The REU's contents are
; lost. A pass plays for at least 15 seconds by the jiffy clock.
; -DTEST=1 runs two passes without keys and stops with 1 at $033C, the figures at $0340 (see the
; end); -DSECONDS=n plays n seconds a pass; -DSPEED=n starts at n degrees a frame; -DNOSYNC=1 shows
; each played frame without waiting for the bottom of the screen, to time the transfers alone;
; -DVERIFY=1 (with TEST) keeps a checksum of each frame stored, by slot at $8000, and counts the
; played frames whose checksum differs (far too slow for a 6510's playback; for the host model).

!cpu 6502
!ifndef TEST { TEST = 0 }
!ifndef SECONDS { SECONDS = 15 }
PASSJIF = SECONDS * 60
!ifndef SPEED { SPEED = 1 }
!ifndef NOSYNC { NOSYNC = 0 }
!ifndef VERIFY { VERIFY = 0 }
MC = 1
DBUF = 1
POLLHOOK = 1        ; spiro_core.a calls POLLAT (poll) as it draws
POLLAT  = poll
POLLEVERY = 2       ; points between polls: a point takes about 1200 cycles on a 6510, and line 251
                    ; to the end of the frame about 3800
!source "spiro_defs.a"

SEED    = $70       ; 2 bytes
J       = $72
PASSES  = $73       ; 2 bytes: passes played
TJ      = $75       ; 3 bytes, playback jiffies, all passes
TFR     = $78       ; 2 bytes, played frames, all passes
COLS    = $7a       ; 3 colors: the pass being built
QUIT    = $7d
NEXT    = $7e       ; a key: end the playing pass once the next is ready
POLLCNT = $7f       ; points to the next poll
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
CAPF    = $cb42     ; 2 bytes: frame slots it holds, up to 2621 in 16M
NF      = $cb44     ; 2 bytes: frames in the loop being built
XP      = $cb46     ; 2 bytes: the REU page xframe uses
SYM     = $cb4a     ; the points every design shares a multiple of
FULL    = $cb4b     ; 1: the loop did not fit
GD      = $cb4c     ; the gcd of the designs' points
BJ      = $cb4d     ; 3 bytes, build jiffies, all passes, from each pass's start to its last frame
BF      = $cb50     ; 2 bytes, built frames, all passes
XCMD    = $cb52
BASEHI  = $cb53
PROBE   = $cb54
STEPD   = $cb55     ; 2 bytes: (degrees a frame * GD) mod 360
ACCD    = $cb57     ; 2 bytes
CNTF    = $cb59     ; 2 bytes
; $cb5b: OUTSIDE with TEST
PLAYON  = $cb5c     ; a pass is playing
PSTATE  = $cb5d     ; its next step: 0 fetch, 1 show at the bottom, 2 wait for the top
PS      = $cb5e     ; 2 bytes: its first slot
PSPG    = $cb60     ; 2 bytes: that slot's page
PN      = $cb62     ; 2 bytes: its frames
PI      = $cb64     ; 2 bytes: the next frame to fetch
PIX     = $cb66     ; 2 bytes: its slot
PPG     = $cb68     ; 2 bytes: its page
BSLOT   = $cb6a     ; 2 bytes: the building pass's first slot
BPG     = $cb6c     ; 2 bytes: its page
BI      = $cb6e     ; 2 bytes: its frames stored
BX      = $cb70     ; 2 bytes: the slot of its next frame
BXPG    = $cb72     ; 2 bytes: that slot's page
PFR     = $cb74     ; 2 bytes: the playing pass's frames shown
PT0     = $cb76     ; 3 bytes: when it started
BT0     = $cb79     ; 3 bytes: when the building pass started
PCOLS   = $cb7c     ; 3 colors: the playing pass
ABORT   = $cb7f     ; a key the frame being drawn must stop for
KEYPEND = $cb80     ; that key
KEYCNT  = $cb81     ; polls to the next look at the keys, while nothing plays
BGF     = $cb82     ; 2 bytes: frames stored while a pass played
WAITS   = $cb84     ; 2 bytes: times a pass waited for slots
ROOM    = $cb86     ; 2 bytes: slots the playing pass leaves
LASTPG  = $cb88     ; 2 bytes: the page of the frame stored last

REUSTAT = $df00
REUCMD  = $df01
REUC64  = $df02
REUADR  = $df04
REULEN  = $df07
REUIRQ  = $df09
REUACR  = $df0a
STASH   = $90       ; execute now, C64 to REU
FETCH   = $91       ; REU to C64
FIXREU  = $40       ; REUACR: the REU address stays put

CROPCOL = 4         ; the first column stored
FRPAGES = 25        ; pages a frame
BUILDOR = $80       ; BUFOR for the bitmap at $A000
BUILDHI = $a0
HIGH    = $4800     ; where the second part of the program runs

; slot and page on a frame, round to slot 0 page 1 at CAPF
!macro nextslot .slot, .page {
        inc .slot
        bne +
        inc .slot+1
+       clc
        lda .page
        adc #FRPAGES
        sta .page
        bcc +
        inc .page+1
+       lda .slot
        cmp CAPF
        bne +
        lda .slot+1
        cmp CAPF+1
        bne +
        lda #0
        sta .slot
        sta .slot+1
        sta .page+1
        lda #1
        sta .page
+
}

; .dst = .src, 2 bytes
!macro copy2 .dst, .src {
        lda .src
        sta .dst
        lda .src+1
        sta .dst+1
}

; carry set if .a (2 bytes) >= .b
!macro cmp2 .a, .b {
        lda .a+1
        cmp .b+1
        bne +
        lda .a
        cmp .b
+
}

        * = $0801
        !word +, 10
        !byte $9e
        !text "2061"
        !byte 0
+       !word 0

start:
        jsr savezp
        lda #<HIGHSRC       ; the part after $2000 to HIGH
        sta PTR
        lda #>HIGHSRC
        sta PTR+1
        lda #<HIGH
        sta PTR+2
        lda #>HIGH
        sta PTR+3
        ldx #>(HIGHLEN + 255)
        ldy #0
-       lda (PTR),y
        sta (PTR+2),y
        iny
        bne -
        inc PTR+1
        inc PTR+3
        dex
        bne -
        jsr reuprobe
        lda BANKS
        ora BANKS+1
        bne +
        lda #<TXTNOREU
        ldy #>TXTNOREU
        jsr printstr
        jmp restorezp
+       lda #$36            ; BASIC out: the build's bitmap at $A000 is RAM
        sta $01
        jsr inittables
        jsr capacity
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
        ldx #$cb8f-PLAYON
-       sta PLAYON,x        ; PLAYON to $cb8f: all 0
        dex
        bpl -
        lda #1
        sta BPG             ; the first pass from slot 0, page 1
        sta POLLCNT
        sta KEYCNT
        jsr clear2
        lda #$3b
        sta $d011
        lda #$18
        sta $d018
        lda $d016
        ora #$10
        sta $d016
        jsr animinit

; ---- a pass: pick its designs and loop, then store its frames ----
pass:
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
        lda #0
        sta ACC
        sta ACC+1
        sta ACC+2
        sta BI
        sta BI+1
        +copy2 BX, BSLOT
        +copy2 BXPG, BPG
        jsr readti
        ldx #2
-       lda T1,x
        sta BT0,x
        dex
        bpl -
        lda PLAYON
        bne bframe
        jsr onscreen        ; nothing playing: this pass on screen as it is stored

bframe:
        +cmp2 BI, NF        ; all stored?
        bcc +
        jmp built
+       lda PLAYON
        beq bdraw
!if TEST {
        jsr playover        ; the test's last pass ends on time, whatever the build
        bcc +
        lda PASSES
        cmp #1
        bne +
        jsr stopplay
        jmp finish
+
}
        sec                 ; slots left beside the playing pass?
        lda CAPF
        sbc PN
        sta ROOM
        lda CAPF+1
        sbc PN+1
        sta ROOM+1
        +cmp2 BI, ROOM
        bcc bdraw
        inc WAITS           ; no: the playing pass's time out, then this pass on screen
        bne +
        inc WAITS+1
+       jsr waitplay
        bcc +
        jmp onkey
+       jsr stopplay
        lda QUIT
        beq +
        jmp finish
+       jsr onscreen

bdraw:
        jsr clearbuild
        lda #BUILDOR
        sta BUFOR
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
        lda ABORT
        beq +
        jmp onkey
+       ldx J
        inx
        cpx #3
        bne -
        lda #BUILDHI
        sta BASEHI
!if TEST {
        jsr cropcheck
}
        +copy2 XP, BXPG
        +copy2 LASTPG, BXPG
        lda #STASH
        jsr xframe
!if VERIFY {
        jsr framesum        ; its checksum by slot
        +copy2 PTR, BX
        jsr sumat
        ldy #0
        lda S1
        sta (PTR),y
        iny
        lda S2
        sta (PTR),y
}
        lda PLAYON
        bne +
        jsr showstored      ; on screen: show it now
        jmp ++
+       inc BGF
        bne ++
        inc BGF+1
++      inc BF
        bne +
        inc BF+1
+       inc BI
        bne +
        inc BI+1
+       +nextslot BX, BXPG
        clc                 ; the rotation on a frame
        lda ACC
        adc STEP
        sta ACC
        lda ACC+1
        adc STEP+1
        sta ACC+1
        lda ACC+2
        adc STEP+2
        sta ACC+2
!if TEST = 0 {
        lda PLAYON          ; on screen, the keys between frames too
        bne +
        jsr keyscan
        lda ABORT
        beq +
        jmp onkey
+
}
        jmp bframe

; the pass is stored: its time into BJ, then it plays once the playing pass is done
built:
        jsr readti
        sec
        lda T1
        sbc BT0
        sta TMP
        lda T1+1
        sbc BT0+1
        sta TMP2
        lda T1+2
        sbc BT0+2
        tax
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
        lda PLAYON
        beq +
        jsr waitplay
        bcs onkey
        jsr stopplay
        lda QUIT
        bne finishj
+       jsr startplay
        +copy2 BSLOT, BX    ; the next pass after this one's frames
        +copy2 BPG, BXPG
        jmp pass
finishj:
        jmp finish

; a key ABORT stopped for: + or - start the building pass again at the new turn; Q stops
onkey:
        lda #0
        sta ABORT
        lda KEYPEND
        cmp #$51            ; Q
        bne +
        lda PLAYON
        beq finishj
        jsr stopplay
        jmp finish
+       ldx #1              ; the playing pass ends once the new one is ready
        stx NEXT
        cmp #'+'
        bne +
        lda SPD
        clc
        adc #1
        jsr setspeed
        jmp pass
+       lda SPD             ; -
        sec
        sbc #1
        jsr setspeed
        jmp pass

; ---- the playback ----

; The playing pass from its first frame, in this pass's colors: PS PN from the building pass
startplay:
        +copy2 PS, BSLOT
        +copy2 PSPG, BPG
        +copy2 PN, NF
        +copy2 PIX, PS
        +copy2 PPG, PSPG
        ldx #2
-       lda COLS,x
        sta PCOLS,x
        dex
        bpl -
        jsr fetchhidden     ; frame 0
        jsr switchshow
        lda #0
        sta PFR+1
        sta NEXT
        sta PI+1
        lda #1
        sta PFR
        sta PI
        +nextslot PIX, PPG
        lda #2              ; frame 0 shows: fetch frame 1 at the top of the screen
        sta PSTATE
        lda PN              ; a loop of one frame stays where it is
        cmp #1
        bne +
        lda PN+1
        bne +
        lda #0
        sta PI
        +copy2 PIX, PS
        +copy2 PPG, PSPG
+       jsr readti
        ldx #2
-       lda T1,x
        sta PT0,x
        dex
        bpl -
        lda #1
        sta PLAYON
        rts

; The playing pass's time and frames into TJ and TFR, and one more pass played
stopplay:
        jsr readti
        sec
        lda T1
        sbc PT0
        sta TMP
        lda T1+1
        sbc PT0+1
        sta TMP2
        lda T1+2
        sbc PT0+2
        tax
        clc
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
        adc PFR
        sta TFR
        lda TFR+1
        adc PFR+1
        sta TFR+1
        inc PASSES
        bne +
        inc PASSES+1
+       lda #0
        sta PLAYON
!if TEST {
        lda PASSES          ; the test stops after two
        cmp #2
        bne +
        inc QUIT
+
}
        rts

; carry set once the playing pass has had its time, or a key ended it
playover:
        lda NEXT
        bne +
        jsr readti
        sec
        lda T1
        sbc PT0
        tax
        lda T1+1
        sbc PT0+1
        tay
        lda T1+2
        sbc PT0+2
        bne +               ; hours
        cpx #<PASSJIF
        tya
        sbc #>PASSJIF
        rts
+       sec
        rts

; Plays until the playing pass's time is out; carry set if a key ABORT stops for came first
waitplay:
-       jsr pollnow
        lda ABORT
        bne +
        lda QUIT
        bne ++
        jsr playover
        bcc -
++      clc
        rts
+       sec
        rts

; Called from drawcurve every POLLEVERY points, and in a loop while nothing is drawn: the
; playback's next step. Uses A X Y, XP, XCMD, BASEHI, and the REU's registers.
poll:
        lda #POLLEVERY
        sta POLLCNT
pollnow:
        lda PLAYON
        bne +
!if TEST = 0 {
        dec KEYCNT          ; nothing playing: the keys now and then
        bne ++
        lda #64
        sta KEYCNT
        jmp keyscan
}
++      rts
+       lda PSTATE
        bne +
        jsr fetchnext       ; 0: the next frame into the hidden buffer
!if NOSYNC {
        jmp flipnext
} else {
        lda #1
        sta PSTATE
        rts
}
+       cmp #1
        bne +
        lda $d011           ; 1: from line 251, show it
        bmi flipnext
        lda $d012
        cmp #251
        bcc ++
flipnext:
        lda VIS
        eor #1
        sta VIS
        jsr show
        inc PFR
        bne +++
        inc PFR+1
+++     lda #2
        sta PSTATE
!if TEST = 0 {
        jmp keyscan
}
++      rts
+       lda $d011           ; 2: back at the top, fetch the next
        bmi ++
        lda $d012
        cmp #251
        bcs ++
        lda #0
        sta PSTATE
++      rts

!if VERIFY {
SUMS    = $8000     ; 2 bytes a slot
S1      = $cb8a
S2      = $cb8b
BAD     = $cb8c     ; 2 bytes
CHECKED = $cb8e     ; 2 bytes
; S1 S2: a Fletcher sum of the stored columns of the buffer at BASEHI * 256 (PTR is free in a poll)
framesum:
        lda #0
        sta S1
        sta S2
        ldx #0
--      lda ROWOFLO,x
        sta PTR
        lda ROWOFHI,x
        clc
        adc BASEHI
        sta PTR+1
        ldy #0
-       lda (PTR),y
        clc
        adc S1
        sta S1
        clc
        adc S2
        sta S2
        iny
        bne -
        inx
        cpx #25
        bne --
        rts
; PTR = SUMS + 2 * the slot in PTR
sumat:
        asl PTR
        rol PTR+1
        lda PTR+1
        clc
        adc #>SUMS
        sta PTR+1
        rts
}

; the playing pass's next frame into the hidden buffer, and on to the one after
fetchnext:
        +copy2 XP, PPG
        jsr fetchhidden
!if VERIFY {
        jsr framesum        ; the checksum it was stored with?
        +copy2 PTR, PIX
        jsr sumat
        ldy #0
        lda S1
        cmp (PTR),y
        bne +
        iny
        lda S2
        cmp (PTR),y
        beq ++
+       inc BAD
        bne ++
        inc BAD+1
++      inc CHECKED
        bne +
        inc CHECKED+1
+
}
        inc PI
        bne +
        inc PI+1
+       +nextslot PIX, PPG
        +cmp2 PI, PN
        bcc +
        lda #0              ; round again
        sta PI
        sta PI+1
        +copy2 PIX, PS
        +copy2 PPG, PSPG
+       rts

; REU page XP into the buffer the VIC does not show
fetchhidden:
        lda VIS             ; hidden: $6000 while $2000 shows, and the other way
        beq +
        lda #$20
        bne ++
+       lda #$60
++      sta BASEHI
        lda #FETCH
        jmp xframe

; nothing playing: the building pass on screen, in its colors, from its last frame stored (none:
; blank)
onscreen:
        lda BI
        ora BI+1
        bne +
        jsr clearhidden
        jmp switchshow
+       +copy2 XP, LASTPG
        jsr fetchhidden
        jmp switchshow

; the frame just stored, at XP, shown from the bottom of the screen
showstored:
        jsr fetchhidden
        jsr waitbottom
        lda VIS
        eor #1
        sta VIS
        jmp show

; to line 251 of the next frame
waitbottom:
!if NOSYNC = 0 {
-       lda $d011           ; past line 255, wait for the next frame
        bmi -
-       lda $d012
        cmp #251
        bcc -
}
        rts

; Shows the hidden buffer in COLS: its screen first, color RAM straight after the flip, ahead of
; the beam, then the other screen
switchshow:
        lda COLS
        asl
        asl
        asl
        asl
        ora COLS+1
        pha
        lda VIS             ; the hidden buffer's screen
        bne +
        lda #>$4400
        bne ++
+       lda #>$0400
++      sta PTR+1
        lda #0
        sta PTR
        pla
        pha
        jsr fill4
        jsr waitbottom
        lda VIS
        eor #1
        sta VIS
        jsr show
        lda COLS+2
        ldx #0
-       sta $d800,x
        sta $d900,x
        sta $da00,x
        sta $db00,x
        inx
        bne -
        lda VIS             ; the other screen
        bne +
        lda #>$4400
        bne ++
+       lda #>$0400
++      sta PTR+1
        lda #0
        sta PTR
        pla
        jmp fill4

!if TEST = 0 {
; One key, if any. + and - set KEYPEND and ABORT, and end the curve being drawn; so does Q, and
; QUIT; another sets NEXT.
keyscan:
        jsr GETIN
        beq +++
        cmp #'+'
        bne +
        ldx SPD
        cpx #9
        beq +++
        bne ++
+       cmp #'-'
        bne +
        ldx SPD
        cpx #-9 & $ff
        beq +++
        bne ++
+       cmp #$51            ; Q
        bne +
        inc QUIT
++      sta KEYPEND
        lda #1
        sta ABORT
        sta CNT             ; the curve ends at this point
        lda #0
        sta CNT+1
        rts
+       lda #1
        sta NEXT
+++     rts
}

; ---- the REU ----

; One frame between the buffer at BASEHI * 256 and REU page XP: A = STASH or FETCH. Each of the 25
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
        adc XP
        sta REUADR+1
        lda XP+1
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

; The stored columns of the buffer at BASEHI * 256 to 0, from REU byte 0, which stays 0
clearat:
        lda #FIXREU
        sta REUACR
        lda #0
        sta REUIRQ
        ldx #0
-       lda ROWOFLO,x
        sta REUC64
        lda ROWOFHI,x
        clc
        adc BASEHI
        sta REUC64+1
        lda #0
        sta REUADR
        sta REUADR+1
        sta REUADR+2
        sta REULEN
        lda #1
        sta REULEN+1
        lda #FETCH
        sta REUCMD
        inx
        cpx #25
        bne -
        lda #0
        sta REUACR
        rts
clearbuild:
        lda #BUILDHI
        sta BASEHI
        jmp clearat
clearhidden:
        lda VIS
        beq +
        lda #$20
        bne ++
+       lda #$60
++      sta BASEHI
        jmp clearat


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

; CAPF = the frame slots the REU holds from page 1, 25 pages each: (BANKS * 256 - 1) / 25
capacity:
        lda #$ff
        sta NUM
        lda BANKS+1         ; 16M: 65535 pages
        beq +
        lda #$ff
        bne ++
+       lda BANKS
        sec
        sbc #1
++      sta NUM+1
        lda #FRPAGES
        sta DEN
        jsr div16
        lda NUM
        sta CAPF
        lda NUM+1
        sta CAPF+1
        rts

; SYM: the smallest multiple of points the designs must share for the loop to fit, 1 if they need
; not
choosesym:
        lda #1
        sta SYM
-       lda SYM
        jsr framesfor
        +cmp2 CAPF, CNTF    ; CNTF <= CAPF: it fits
        bcs ++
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

!if TEST {
; OUTSIDE += 1 for each byte the frame at BASEHI * 256 set outside the stored columns (it runs
; between curves, so PTR is free)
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

; the build's whole bitmap to 0, once
clear2: +clearbitmapat $a000

!if * > $2000 { !error "the program runs into the bitmap at $2000" }

; ---- the part start copies to $4800, free RAM in bank 1, before the bitmaps are cleared ----
HIGHSRC
!pseudopc HIGH {
finish:
        jsr animdone
        lda #$37            ; BASIC back
        sta $01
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
        lda BGF             ; n while a pass played, n waits
        sta N24
        lda BGF+1
        sta N24+1
        lda #0
        sta N24+2
        jsr printnum
        lda #<TXTBG
        ldy #>TXTBG
        jsr printstr
        lda WAITS
        sta N24
        lda WAITS+1
        sta N24+1
        jsr printnum
        lda #<TXTWAITS
        ldy #>TXTWAITS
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
-       lda BF,x            ; OUTSIDE; $0352: BGF(2) WAITS(2) CAPF(2)
        sta $0340,x
        lda BGF,x
        sta $0352,x
        lda WAITS,x
        sta $0354,x
        lda CAPF,x
        sta $0356,x
!if VERIFY {
        lda BAD,x           ; $0358: BAD(2) CHECKED(2)
        sta $0358,x
        lda CHECKED,x
        sta $035a,x
}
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
TXTBG     !pet " of them while a pass played,", 13, "waiting ", 0
TXTWAITS  !pet " times for reu room", 13, 0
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

}
HIGHEND
HIGHLEN = HIGHEND - HIGHSRC
!if HIGH + HIGHLEN > $6000 { !error "the part at $4800 runs into the bitmap at $6000" }
