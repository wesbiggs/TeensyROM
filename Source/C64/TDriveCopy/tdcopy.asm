; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Wes Biggs
; TDrive Copy Utility (TDCOPY), ACME 0.97. In the TR menu's Utilities; tools/build-c64.mjs builds the menu's tdcopy.prg.h from it, and
; tools/c64/tdcopy-run.test.mjs runs that header on the host 6502 against the TDrive engine. Until it moved here it was teensyrom-tdrive's
; util/tdcopy.s (ca65); this port assembled to the same bytes before three lines that filled all 40 columns lost their last character.
; The ca65 macros are expanded at each use: PS is "jsr pstr" and the string's bytes ending in 0, CMDS is "jsr cmdbeg", "jsr cmdps" and
; the string, CR is "lda #13", "jsr CHROUT". The tables are labels from $2800 at the end, so they take no room in the PRG.
; TDCOPY: copy files or whole disks between any two drive units (real IEC drives, SD, USB), entirely in machine code.
; Loads at $0801 with a BASIC "10 SYS 2061" stub. A menu offers:
; F  files: asks for a source and a destination unit, lists the source disk (PRG, SEQ, USR) and copies the selected files 2 KB at a
;    time through the KERNAL (CHKIN/CHRIN from the source, CHKOUT/CHROUT to the destination), checking the destination's error channel
;    after every chunk.
; D  a whole disk: the 683 sectors of a 35-track 1541 disk, one at a time through a buffer channel on each side ("#", U1 on the source,
;    B-P + U2 on the destination), so a .D64 image goes onto a real floppy or a floppy into a new .D64 image (any two units work). A tdrive
;    source may first mount an image (CD:path); a tdrive destination gets a new image (N:NAME.D64) or the mounted one is written over; a real
;    destination may be formatted first with the source's disk name and ID. Read errors are copied as they come and counted; the screen
;    shows a map of the sectors (columns are tracks).
; Tables live at $2800-$3FFF (BSS, not in the PRG), the copy buffer at $C000-$C7FF (in disk mode: the sector at $C000, track 18 sector 0
; of the source at $C100). Messages are upper case ASCII, which is also the default-mode PETSCII (the upper-case character set is kept).
; Colours follow the TR menu, as in TDrive Config: its seven colour references come as the third line of "!STATE" from a tdrive unit (the
; menu's defaults otherwise). Bytes C_BAN..C_NAME in a printed string select one; a reverse banner, keys in reverse in the option colour.
!cpu 6502

SETLFS  = $FFBA
SETNAM  = $FFBD
OPEN    = $FFC0
CLOSE   = $FFC3
CHKIN   = $FFC6
CHKOUT  = $FFC9
CLRCHN  = $FFCC
CHRIN   = $FFCF
CHROUT  = $FFD2
GETIN   = $FFE4
LISTEN  = $FFB1
SECOND  = $FF93
UNLSN   = $FFAE
PLOT    = $FFF0
STATUS  = $90
STOPKEY = $91           ; $7F while RUN/STOP is down
TXTCOL  = $0286
BORDER  = $D020
BGCOL   = $D021
!ifndef DEV0REG {
DEV0REG = $DE10         ; tdrive (KERNAL build): current device number of the SD unit (0 = none), $DE11 the USB unit's (teensyrom-tdrive's VICE mock: -DDEV0REG=$C806)
}
MBXK    = DEV0REG-6     ; the KERNAL build's mailbox (tdrive/tdrive_io.h): $DE0A, the mock's $C800
MBXA    = $DF40         ; the TDrive agent's (teensyrom-tdrive docs/DESIGN.md 53): registers at IO2, IO1 is its code
M_CMD   = 0             ; register offsets from either base
M_ARG   = 1
M_DATA  = 2
M_STAT  = 3
M_ST    = 4
M_DEV0  = 6             ; +7 the USB unit's
!ifndef MIODESC {
MIODESC = $DF38         ; TeensyROM Multi IO's descriptor: "TR", Mask1, Mask2, Cfg1, Cfg2 of the running set (the standalone TDrive
                        ; handlers answer it too). Mask1 $20: TDrive runs; with it Cfg1 $20: the agent, else its KERNAL (the mock: -DMIODESC=$C838)
}
VIO_SCAN = 14           ; command: the bus scan starts; DATA = units that need a number
VIO_FREE = 15           ; command: nobody answered at ARG; DATA = units still waiting
STAT_OK = $5A
STAT_NOTMINE = $A5
STAT_SCAN = $3C
SCREEN  = $0400
COLRAM  = $D800

P1      = $FB           ; $FB-$FE are free for the user
PTR     = $FB           ; chunk copy pointer
P2      = $FD
END     = $FD           ; chunk end pointer (only while a chunk runs)
BUF     = $C000         ; 2 KB buffer $C000-$C7FF
BUFEND  = $C8
HBLK    = $C100         ; disk mode: track 18 sector 0 of the source (disk name at +$90, ID at +$A2)
MAXF    = 254           ; files kept from a directory
LINEMAX = 62
INMAX   = 60            ; line input
CMDMAX  = 80
C_BAN   = 3             ; string bytes 3-7: colour reference 2-6 of the TR menu (THEME: background, border, banner, time, option, sources, name)
C_TIME  = 4
C_OPT   = 5
C_SRC   = 6
C_NAME  = 7
MDOS    = 4             ; message kinds for a failed copy
MREAD   = 3
MWRITE  = 2
MCHAN   = 1
MSTOP   = 5


* = $0801
        !word nxt
        !word 10
        !text $9E, "2061", 0
nxt     !word 0

start
!if start != 2061 { !error "the SYS address in the BASIC stub must match" }
        lda BORDER              ; the colours to give back on Q
        and #15
        sta OC
        lda BGCOL
        and #15
        sta OB
        lda TXTCOL
        and #15
        sta OT
        jsr pstr                ; the upper-case character set, and Shift+C= may not switch it
        !byte 142, 8, 0
        lda #8
        jsr probe               ; the KERNAL build: the first bus access also runs the tdrive scan that numbers the units
        lda #0
        sta TD0
        sta TD1
        jsr findmb              ; which TDrive handler answers, if any (P1 = its registers)
        bcs @nodv
        bit AGENT
        bpl @nos
        jsr agscan              ; the agent's numbers are provisional until a bus scan, which its stock LISTEN above does not start
@nos    ldx #1
        ldy #M_DEV0+1
@dv     lda (P1),y              ; the tdrive units (0 = none)
        cmp #8
        bcc @no
        cmp #31
        bcc @ok
@no     lda #0
@ok     sta TD0,x
        dey
        dex
        bpl @dv
@nodv
        jsr readtheme
        lda THEME+1
        sta BORDER
        lda THEME
        sta BGCOL
        lda TD0
        bne @dok
        lda #9
@dok    sta DU                  ; destination default: the SD unit
        lda #8
        cmp DU
        bne @s8
        lda #9
@s8     sta SU                  ; source default: 8 (9 when that is the destination)

menu    jsr banner
        jsr pstr
        !text C_SRC, "COPY BETWEEN ANY TWO UNITS: REAL DRIVES", 13, "THE SD CARD AND THE USB STICK.", 13, 13, 0
        jsr punits
        jsr pstr
        !text 13, 18, C_OPT, " F ", 146, C_SRC, " COPY FILES", 13, 13, 18, C_OPT, " D ", 146, C_SRC, " COPY A WHOLE DISK, SECTOR BY SECTOR", 13, 0
        jsr pstr
        !text "    (.D64 IMAGE TO FLOPPY AND BACK)", 13, 13, 18, C_OPT, " Q ", 146, C_SRC, " QUIT", 13, 0
@k      jsr getkey
        cmp #'F'
        bne @1
        jmp files
@1      cmp #'D'
        bne @2
        jmp disk
@2      cmp #'Q'
        bne @k
        lda OC
        sta BORDER
        lda OB
        sta BGCOL
        lda OT
        sta TXTCOL
        jsr pstr
        !byte $93, 0
        rts

; clear the screen and draw the banner across row 0 (its 40th column straight into the screen: printing it would link rows 0 and 1)
banner  jsr pstr
        !text C_NAME, $93, C_BAN, 18, "                TDCOPY                 ", 146, 13, 0
        lda #$A0
        sta SCREEN+39
        lda THEME+2
        sta COLRAM+39
        rts

; "TDRIVE: SD UNIT 8  USB UNIT 9" / "TDRIVE: NOT ACTIVE"
punits  jsr pstr
        !text C_SRC, "TDRIVE: ", 0
        lda TD0
        ora TD1
        bne @a
        jsr pstr
        !text C_TIME, "NOT ACTIVE", 13, 0
        rts
@a      lda TD0
        beq @u
        jsr pstr
        !text "SD UNIT ", C_NAME, 0
        lda TD0
        jsr pbyte0
        jsr pstr
        !text C_SRC, "  ", 0
@u      lda TD1
        beq @e
        jsr pstr
        !text "USB UNIT ", C_NAME, 0
        lda TD1
        jsr pbyte0
@e      lda #13
        jsr CHROUT
        rts

; Z set when unit A is a tdrive unit
isvd    cmp TD0
        beq @y
        cmp TD1
@y      rts

; ---------------------------------------------------------------------------------------------------------------------------------
; Ask for the source and destination units (SU, DU) until both are valid, different and answer on the bus.
askunits
        jsr pstr
        !text C_SRC, "COPY FROM UNIT (", 0
        lda SU
        jsr pbyte0
        jsr pstr
        !text "): ", C_NAME, 0
        jsr readline
        lda #13
        jsr CHROUT
        lda INLEN
        beq @1
        jsr parse_unit
        sta SU
@1      jsr pstr
        !text C_SRC, "COPY TO UNIT (", 0
        lda DU
        jsr pbyte0
        jsr pstr
        !text "): ", C_NAME, 0
        jsr readline
        lda #13
        jsr CHROUT
        lda INLEN
        beq @2
        jsr parse_unit
        sta DU
@2      lda SU
        cmp #8
        bcc @bad
        cmp #31
        bcs @bad
        lda DU
        cmp #8
        bcc @bad
        cmp #31
        bcs @bad
        lda SU
        cmp DU
        beq @bad
        jsr probe
        bne @nosu
        lda DU
        jsr probe
        bne @nodu
        rts
@bad    jsr pstr
        !text C_TIME, "BAD UNIT NUMBERS", 13, 0
        jmp askunits
@nosu   jsr pstr
        !text C_TIME, "NOTHING ON UNIT ", 0
        lda SU
        jmp @nomsg
@nodu   jsr pstr
        !text C_TIME, "NOTHING ON UNIT ", 0
        lda DU
@nomsg  jsr pbyte0
        lda #13
        jsr CHROUT
        jmp askunits

; the command channels: 15 on the source, 14 on the destination
openchans
        lda #15
        ldx SU
        ldy #15
        jsr openc
        lda #14
        ldx DU
        ldy #15
        jmp openc

; close everything and go back to the menu
waitback
        jsr pstr
        !text C_SRC, "PRESS A KEY", 13, 0
        jsr getkey
back    lda #3
        jsr CLOSE
        lda #2
        jsr CLOSE
        lda #14
        jsr CLOSE
        lda #15
        jsr CLOSE
        jsr CLRCHN
        jmp menu

; ---------------------------------------------------------------------------------------------------------------------------------
files   jsr banner
        jsr pstr
        !text C_SRC, "COPY FILES (PRG, SEQ, USR)", 13, 13, 0
        jsr askunits
        jsr openchans
        jsr pstr
        !text C_SRC, "READING DIRECTORY OF UNIT ", 0
        lda SU
        jsr pbyte0
        lda #13
        jsr CHROUT
        jsr readdir
        lda NF
        bne @list
        jsr pstr
        !text C_TIME, "NO FILES TO COPY", 13, 0
        jmp waitback
@list   jsr listing

prompt  jsr pstr
        !text 13, C_SRC, "COPY: A=ALL, OR 1,3,5-8 (RETURN=MENU)", 13, C_NAME, 0
        jsr readline
        lda #13
        jsr CHROUT
        lda INLEN
        bne @sel0
        jmp back
@sel0   jsr parse_sel
        lda NM
        bne @sel
        jsr pstr
        !text C_TIME, "NOTHING SELECTED", 13, 0
        jmp prompt
@sel    jsr pstr
        !byte C_SRC, 0
        lda NM
        jsr pbyte0
        jsr pstr
        !text " SELECTED. REPLACE EXISTING (Y/N)?", C_NAME, 0
        jsr yesno
        lda #0
        rol
        sta OW
        lda #13
        jsr CHROUT
        lda #0
        sta NC
        sta NX
        sta NR
        sta AB
        sta IDX
@cl     ldx IDX
        lda SEL,x
        beq @skip
        jsr copy_file
        lda AB
        bne @done
@skip   inc IDX
        lda IDX
        cmp NF
        bcc @cl
@done   jsr pstr
        !byte 13, C_TIME, 0
        lda NC
        jsr pbyte0
        jsr pstr
        !text " COPIED, ", 0
        lda NX
        jsr pbyte0
        jsr pstr
        !text " SKIPPED, ", 0
        lda NR
        jsr pbyte0
        jsr pstr
        !text " FAILED", 0
        lda #13
        jsr CHROUT
        jmp prompt

; Y or N (either case), echoed; carry set = yes
yesno   jsr getkey
        cmp #$59
        beq @y
        cmp #$D9
        beq @y
        cmp #$4E
        beq @n
        cmp #$CE
        bne yesno
@n      jsr CHROUT
        lda #13
        jsr CHROUT
        clc
        rts
@y      jsr CHROUT
        lda #13
        jsr CHROUT
        sec
        rts

; ---------------------------------------------------------------------------------------------------------------------------------
; Is anything listening on unit A? LISTEN + SECOND, as the KERNAL bus scan does it. Returns A = ST (Z set = present).
probe   ldx #0
        stx STATUS              ; ST collects bits: an EOF left from an earlier read would look like "nothing there"
        jsr LISTEN
        lda #$6F
        jsr SECOND
        lda STATUS
        pha
        bne @gone
        jsr UNLSN
@gone   lda #0
        sta STATUS
        pla
        rts

; Which registers: when the descriptor reads "TR" with TDrive in its set, the agent's (MBXA) if Cfg1 says the agent, else the KERNAL
; build's (MBXK). Reads only: under the agent IO1 is its code, under the TR menu's own handler IO1 holds menu registers. Four tries, as
; the KERNAL's td_here (a late answer reads a mixed byte). C=0 found: P1 = the base, AGENT = $80 for the agent's, else 0. C=1: no
; TDrive handler.
findmb  ldx #4
@try    lda MIODESC
        cmp #$54                ; "T"
        bne @n
        lda MIODESC+1
        cmp #$52                ; "R"
        bne @n
        lda MIODESC+2           ; Mask1: TDrive
        and #$20
        beq @n
        lda MIODESC+4           ; Cfg1: the agent
        and #$20
        bne @a
        lda #<MBXK
        ldy #>MBXK
        ldx #0
        beq @set
@a      lda #<MBXA
        ldy #>MBXA
        ldx #$80
        bne @set
@n      dex
        bne @try
        sec
        rts
@set    sta P1
        sty P1+1
        stx AGENT
        clc
        rts

; The agent's bus scan, as TDrive Config's agscan (and the KERNAL's bus_scan) does it: VIO_SCAN, then LISTEN + SECOND on each number
; (the stock routines: the agent hooks only the vectored calls) and VIO_FREE for each one nobody answers at, until every unit has one.
; Otherwise the agent's engine would scan at the first OPEN, after this program had read DEV0/DEV1 (a real drive at 8 would be taken
; for the SD unit). Needs P1 from findmb.
agscan  lda #VIO_SCAN
        jsr mcall
        bcs @out                ; not answered
        cmp #0
        beq @out                ; no unit needs a number
        lda #8
        sta SDV
@p      lda #0
        sta STATUS
        lda SDV
        jsr LISTEN
        lda STATUS
        bmi @free               ; nothing on the bus at all
        lda #$6F
        jsr SECOND
        lda STATUS
        bmi @free
        jsr UNLSN               ; a real device is there
@nx     inc SDV
        lda SDV
        cmp #31
        bcc @p
@out    lda #0
        sta STATUS
        rts
@free   lda SDV
        ldy #M_ARG
        sta (P1),y
        lda #VIO_FREE
        jsr mcall
        bcs @out
        cmp #0
        bne @nx                 ; a unit still needs a number
        beq @out

; one mailbox command A at P1: C=0 answered (A = DATA), C=1 not (not mine, a bus-scan request, or no answer in about a second)
mcall   ldy #M_CMD
        sta (P1),y
        lda #0
        sta MW0
        sta MW1
        ldy #M_STAT
@w      lda (P1),y
        cmp #STAT_OK
        beq @ok
        cmp #STAT_NOTMINE
        beq @no
        cmp #STAT_SCAN
        beq @no
        inc MW0
        bne @w
        inc MW1
        bne @w
@no     sec
        rts
@ok     ldy #M_DATA
@d      lda (P1),y              ; read twice in a row until two agree, as the KERNAL does
        cmp (P1),y
        bne @d
        clc
        rts

; open logical file A on device X, secondary Y, without a name (the command channel)
openc   jsr SETLFS
        lda #0
        jsr SETNAM
        jmp OPEN

; open logical file A on device X, secondary Y, with the name in CMD (CMDLEN bytes)
openn   jsr SETLFS
        lda CMDLEN
        ldx #<CMD
        ldy #>CMD
        jsr SETNAM
        jmp OPEN

; wait for a key
getkey  jsr GETIN
        beq getkey
        rts

; print the string that follows the JSR (zero terminated); bytes C_BAN..C_NAME set the text colour from THEME
pstr    pla
        sta P1
        pla
        sta P1+1
        ldy #1
@l      lda (P1),y
        beq @d
        cmp #C_NAME+1
        bcs @ch
        cmp #C_BAN
        bcc @ch
        tax
        lda THEME-1,x
        sta TXTCOL
        jmp @n
@ch     jsr CHROUT
@n      iny
        bne @l
@d      tya
        clc
        adc P1
        tax
        lda P1+1
        adc #0
        pha
        txa
        pha
        rts

; NUM (24 bit) / 10 -> NUM, remainder in A
div10   ldx #24
        lda #0
@l      asl NUM
        rol NUM+1
        rol NUM+2
        rol
        cmp #10
        bcc @n
        sbc #10
        inc NUM
@n      dex
        bne @l
        rts

; print NUM in decimal, right justified in A columns
pdec    sta WID
        ldy #0
@div    jsr div10
        clc
        adc #'0'
        pha
        iny
        lda NUM
        ora NUM+1
        ora NUM+2
        bne @div
        sty CNT
        lda WID
        sec
        sbc CNT
        bcc @out
        beq @out
        sta PADC
@pad    lda #' '
        jsr CHROUT
        dec PADC
        bne @pad
@out    pla
        jsr CHROUT
        dec CNT
        bne @out
        rts

; print A in decimal
pbyte0  sta NUM
        lda #0
        sta NUM+1
        sta NUM+2
        jmp pdec

; ---------------------------------------------------------------------------------------------------------------------------------
; Line input into INBUF (zero terminated, INLEN characters): digits , - and A (readline) or any printable character but the
; quote (readtext, for paths); DEL edits; RETURN ends.
readline
        lda #0
        beq rl
readtext
        lda #1
rl      sta RLM
        lda #0
        sta INLEN
        sta INBUF
@cur    jsr pstr                       ; a reverse-video cursor
        !text $12, " ", $92, $9D, 0
        jsr getkey
        sta CH
        jsr pstr
        !text " ", $9D, 0
        lda CH
        cmp #13
        beq @ret
        cmp #$14
        bne @chr
        lda INLEN
        beq @cur
        dec INLEN
        ldy INLEN
        lda #0
        sta INBUF,y
        lda #$14
        jsr CHROUT
        jmp @cur
@chr    ldx RLM
        beq @dig
        cmp #34
        beq @cur
        cmp #$20
        bcc @cur
        cmp #$60
        bcc @acc
        cmp #$C1
        bcc @cur
        cmp #$DB
        bcc @acc
        bcs @cur
@dig    cmp #','
        beq @acc
        cmp #'-'
        beq @acc
        cmp #'0'
        bcc @cur
        cmp #':'
        bcc @acc
        cmp #$41
        beq @acc
        cmp #$C1
        bne @cur
@acc    ldy INLEN
        cpy #INMAX
        bcs @cur
        sta INBUF,y
        iny
        lda #0
        sta INBUF,y
        inc INLEN
        lda CH
        jsr CHROUT
        jmp @cur
@ret    rts

; INBUF digits -> A (0 = not a valid number)
parse_unit
        lda #0
        sta TMP
        tay
@l      lda INBUF,y
        beq @d
        sec
        sbc #'0'
        cmp #10
        bcs @bad
        sta T1
        lda TMP
        cmp #25
        bcs @bad
        asl
        sta T2
        asl
        asl
        clc
        adc T2
        clc
        adc T1
        sta TMP
        iny
        bne @l
@d      lda TMP
        rts
@bad    lda #0
        rts

; ---------------------------------------------------------------------------------------------------------------------------------
; INBUF -> SEL[], NM: "A" selects all, otherwise numbers and ranges (1,3,5-8; "5-" runs to the end).
parse_sel
        lda #0
        tax
@clr    sta SEL,x
        inx
        cpx #MAXF
        bcc @clr
        sta NM
        lda INBUF
        cmp #$41
        beq @all
        cmp #$C1
        bne @tok
@all    ldx #0
        lda #1
@a1     sta SEL,x
        inx
        cpx NF
        bcc @a1
        lda NF
        sta NM
        rts
@tok    lda #0
        sta V
        sta V+1
        sta LO
        sta LO+1
        sta RG
        sta PI
@lp     ldy PI
        lda INBUF,y
        sta CH
        sec
        sbc #'0'
        cmp #10
        bcs @nd
        sta T1
        lda V+1                 ; V >= 1024: stays out of range
        cmp #4
        bcs @adv
        lda V                   ; V = V * 10 + digit
        sta T2
        lda V+1
        sta T3
        asl V
        rol V+1
        asl V
        rol V+1
        clc
        lda V
        adc T2
        sta V
        lda V+1
        adc T3
        sta V+1
        asl V
        rol V+1
        clc
        lda V
        adc T1
        sta V
        bcc @adv
        inc V+1
@adv    inc PI
        jmp @lp
@nd     lda CH
        cmp #'-'
        bne @sep
        lda V
        sta LO
        lda V+1
        sta LO+1
        lda #0
        sta V
        sta V+1
        lda #1
        sta RG
        jmp @adv
@sep    jsr dorange
        lda #0
        sta V
        sta V+1
        sta LO
        sta LO+1
        sta RG
        lda CH
        bne @adv
        rts

dorange
        lda V
        sta HI
        lda V+1
        sta HI+1
        lda RG
        bne @r
        lda V
        sta LO
        lda V+1
        sta LO+1
        jmp @chk
@r      lda V                   ; "5-": up to the last file
        ora V+1
        bne @chk
        lda NF
        sta HI
        lda #0
        sta HI+1
@chk    lda LO+1
        bne @out
        lda LO
        beq @out
        lda NF
        cmp LO
        bcc @out                ; lo > nf
        lda HI+1
        bne @cl
        lda NF
        cmp HI
        bcs @ok
@cl     lda NF
        sta HI
@ok     lda HI
        cmp LO
        bcc @out
        ldx LO
        dex
@m      lda SEL,x
        bne @s
        lda #1
        sta SEL,x
        inc NM
@s      inx
        cpx HI
        bcc @m
@out    rts

; ---------------------------------------------------------------------------------------------------------------------------------
; NAMES + A*16 -> P2
nameptr
        sta P2
        lda #0
        sta P2+1
        ldx #4
@s      asl P2
        rol P2+1
        dex
        bne @s
        lda P2+1
        clc
        adc #>NAMES
        sta P2+1
        rts

; Read the directory of unit SU: NF files (P, S, U only) into NAMES/NLEN/TYP/BLO/BHI, the header line into HDR, SK others skipped.
readdir
        lda #0
        sta NF
        sta SK
        sta HAVEHDR
        lda #1
        ldx SU
        ldy #0
        jsr SETLFS
        lda #1
        ldx #<dollar
        ldy #>dollar
        jsr SETNAM
        jsr OPEN
        lda #0
        sta STATUS
        ldx #1
        jsr CHKIN
        jsr CHRIN               ; load address
        jsr CHRIN
@next   jsr CHRIN               ; link
        sta T0
        jsr CHRIN
        ora T0
        sta T0
        lda STATUS
        and #$40
        beq @e4x
        jmp @end
@e4x
        lda T0
        bne @e3x
        jmp @end
@e3x
        lda STATUS
        and #$BF
        beq @e2x
        jmp @err
@e2x
        jsr CHRIN               ; blocks
        sta BL
        jsr CHRIN
        sta BH
        lda #0
        sta LLEN
@rl     jsr CHRIN
        sta CH
        lda STATUS
        and #$BF
        beq @e1x
        jmp @err
@e1x
        lda CH
        beq @eol
        ldy LLEN
        cpy #LINEMAX
        bcs @rl
        sta LINE,y
        inc LLEN
        jmp @rl
@eol    ldy LLEN
        lda #0
        sta LINE,y
        lda HAVEHDR
        bne @entry
        lda #1
        sta HAVEHDR
        ldy #0                  ; the first line is the disk header
@h      lda LINE,y
        sta HDR,y
        beq @hd
        iny
        cpy #39
        bcc @h
        lda #0
        sta HDR,y
@hd     jmp @next
@entry  lda #0
        sta Q1
        sta Q2
        tay
@q      cpy LLEN
        bcs @qd
        lda LINE,y
        cmp #34
        bne @qn
        tya
        clc
        adc #1                  ; 1-based position
        sta Q2
        ldx Q1
        bne @qn
        sta Q1
@qn     iny
        bne @q
@qd     lda Q1
        cmp Q2
        bcc @q1
        jmp @sk
@q1
        ldy Q2                  ; the first letter after the closing quote is the type
@t      cpy LLEN
        bcs @notype
        lda LINE,y
        cmp #$41
        bcc @tn
        cmp #$5B
        bcc @gott
@tn     iny
        bne @t
@notype lda #0
@gott   sta TC
        cmp #'P'
        beq @v
        cmp #'S'
        beq @v
        cmp #'U'
        bne @sk
@v      lda NF
        cmp #MAXF
        bcs @sk
        ldx NF
        lda TC
        sta TYP,x
        lda BL
        sta BLO,x
        lda BH
        sta BHI,x
        lda Q2
        sec
        sbc Q1
        sbc #1
        cmp #17
        bcc @ln
        lda #16
@ln     sta NLEN,x
        lda NF
        jsr nameptr
        ldx NF
        lda NLEN,x
        sta NAMLEN
        ldy #0
@cp     cpy NAMLEN
        bcs @cpd
        sty TMPI
        tya
        clc
        adc Q1
        tay
        lda LINE,y              ; the name starts at 0-based index Q1
        ldy TMPI
        sta (P2),y
        iny
        bne @cp
@cpd    inc NF
        jmp @next
@sk     lda SK
        cmp #255
        beq @skd
        inc SK
@skd    jmp @next
@err    jsr pstr
        !text "DIRECTORY READ ERROR", 13, 0
        lda #0
        sta NF
@end    lda #1
        jsr CLOSE
        jmp CLRCHN

dollar  !text "$"

; Show the directory: header, count, one line per file, a key press after each screenful.
listing
        jsr banner
        jsr pstr
        !byte C_NAME, 0
        ldy #0
@hl     lda HDR,y
        beq @hd
        jsr CHROUT
        iny
        bne @hl
@hd     jsr pstr
        !byte 13, C_SRC, 0
        lda NF
        jsr pbyte0
        jsr pstr
        !text " FILES", 0
        lda SK
        beq @nosk
        jsr pstr
        !text ", ", 0
        lda SK
        jsr pbyte0
        jsr pstr
        !text " NOT LISTED (REL, DEL OR TOO MANY)", 0
@nosk   lda #13
        jsr CHROUT
        lda #4
        sta LN
        lda #0
        sta LI
@row    lda LI
        clc
        adc #1
        sta NUM
        lda #0
        sta NUM+1
        sta NUM+2
        lda #3
        jsr pdec
        jsr pstr
        !text " ", C_NAME, 34, 0
        ldx LI
        lda NLEN,x
        sta NAMLEN
        lda LI
        jsr nameptr
        ldy #0
@nm     cpy NAMLEN
        bcs @np
        lda (P2),y
        jsr CHROUT
        iny
        bne @nm
@np     jsr pstr
        !byte 34, 0
        lda #16
        sec
        sbc NAMLEN
        sta PADC
@pd     lda PADC
        beq @pe
        lda #' '
        jsr CHROUT
        dec PADC
        jmp @pd
@pe     jsr pstr
        !text C_SRC, " ", 0
        ldx LI
        lda TYP,x
        jsr CHROUT
        ldx LI
        lda BLO,x
        sta NUM
        lda BHI,x
        sta NUM+1
        lda #0
        sta NUM+2
        lda #4
        jsr pdec
        lda #13
        jsr CHROUT
        inc LN
        lda LN
        cmp #23
        bcc @nx
        lda LI
        clc
        adc #1
        cmp NF
        bcs @nx                 ; no pause after the last line
        jsr pstr
        !text C_TIME, "-- PRESS A KEY --", C_SRC, 0
        jsr getkey
        lda #13
        jsr CHROUT
        lda #0
        sta LN
@nx     inc LI
        lda LI
        cmp NF
        bcs @ret
        jmp @row
@ret    rts

; ---------------------------------------------------------------------------------------------------------------------------------
; Read the error channel of logical file A (15 = source, 14 = destination): ERRBUF = "NN,MESSAGE,TT,SS", ENUM = NN (255 = not understood).
rderr   tax
        jsr CHKIN
        lda #0
        sta STATUS
        sta EI
@l      jsr CHRIN
        ldy EI
        cmp #13
        beq @e
        sta ERRBUF,y
        inc EI
        lda STATUS
        bne @e
        lda EI
        cmp #46
        bcc @l
@e      ldy EI
        lda #0
        sta ERRBUF,y
        sty ERRLEN
        jsr CLRCHN
        lda ERRBUF
        sec
        sbc #'0'
        cmp #10
        bcs @bad
        sta TMP
        asl
        asl
        adc TMP
        asl
        sta TMP
        lda ERRBUF+1
        sec
        sbc #'0'
        cmp #10
        bcs @bad
        clc
        adc TMP
        sta ENUM
        rts
@bad    lda #255
        sta ENUM
        rts

penum   lda ENUM
        jmp pbyte0

; the message part of the error channel text (between the first and the second comma)
pemsg   lda ERRLEN
        cmp #4
        bcc @d
        lda #3
        sta TMPI
@l      ldy TMPI
        lda ERRBUF,y
        beq @d
        cmp #','
        beq @d
        jsr CHROUT
        inc TMPI
        bne @l
@d      rts

; ---------------------------------------------------------------------------------------------------------------------------------
; file IDX: NAMBUF/NAMLEN/TYPC from the tables
setname
        lda IDX
        jsr nameptr
        ldx IDX
        lda NLEN,x
        sta NAMLEN
        lda TYP,x
        sta TYPC
        ldy #0
@c      cpy NAMLEN
        bcs @d
        lda (P2),y
        sta NAMBUF,y
        iny
        bne @c
@d      rts

; CMD = "NAME,T,A" (A = R or W)
mkcmd   sta MODE
        ldy #0
@c      cpy NAMLEN
        bcs @t
        lda NAMBUF,y
        sta CMD,y
        iny
        bne @c
@t      lda #','
        sta CMD,y
        iny
        lda TYPC
        sta CMD,y
        iny
        lda #','
        sta CMD,y
        iny
        lda MODE
        sta CMD,y
        iny
        sty CMDLEN
        rts

; send "S:NAME" to the destination's command channel
scratch
        ldx #14
        jsr CHKOUT
        lda #'S'
        jsr CHROUT
        lda #':'
        jsr CHROUT
        lda #0
        sta TMPI
@c      lda TMPI
        cmp NAMLEN
        bcs @e
        tay
        lda NAMBUF,y
        jsr CHROUT
        inc TMPI
        bne @c
@e      lda #13
        jsr CHROUT
        jmp CLRCHN

; why a copy failed (MK)
pmsg    lda MK
        cmp #MCHAN
        bne @a
        jsr pstr
        !text "CHANNEL ERROR ", 0
        lda RESEP
        jmp pbyte0
@a      cmp #MWRITE
        bne @b
        jsr pstr
        !text "WRITE FAILED, ST ", 0
        lda RESWS
        jmp pbyte0
@b      cmp #MREAD
        bne @c
        jsr pstr
        !text "READ FAILED, ST ", 0
        lda RESRS
        jmp pbyte0
@c      cmp #MDOS
        bne @d
        jsr penum
        jsr pstr
        !text " ", 0
        jmp pemsg
@d      cmp #MSTOP
        bne @e
        jsr pstr
        !text "STOPPED", 0
        rts
@e      jsr pstr
        !text "ERROR", 0
        rts

; Copy file IDX from unit SU to unit DU.
copy_file
        jsr setname
        jsr pstr
        !byte C_SRC, 0
        lda IDX
        clc
        adc #1
        sta NUM
        lda #0
        sta NUM+1
        sta NUM+2
        lda #3
        jsr pdec
        jsr pstr
        !text " ", C_NAME, 34, 0
        ldy #0
@pn     cpy NAMLEN
        bcs @pe
        lda NAMBUF,y
        jsr CHROUT
        iny
        bne @pn
@pe     jsr pstr
        !text 34, " ", C_TIME, 0
        ldy #0
@bd     cpy NAMLEN              ; names the command syntax cannot carry
        bcs @okname
        lda NAMBUF,y
        cmp #'*'
        beq @odd
        cmp #','
        beq @odd
        cmp #':'
        beq @odd
        cmp #'='
        beq @odd
        cmp #'?'
        beq @odd
        iny
        bne @bd
@odd    jsr pstr
        !text "SKIPPED (ODD NAME)", 13, 0
        inc NX
        rts
@okname lda #'R'
        jsr mkcmd
        lda #2
        ldx SU
        ldy #2
        jsr openn
        lda #15
        jsr rderr
        lda ENUM
        beq @ropen
        lda #2
        jsr CLOSE
        jsr pstr
        !text "READ ERROR ", 0
        jsr penum
        lda #13
        jsr CHROUT
        inc NR
        rts
@ropen  lda #'W'
        jsr mkcmd
        lda #3
        ldx DU
        ldy #3
        jsr openn
        lda #14
        jsr rderr
        lda ENUM
        cmp #63                 ; file exists
        bne @chk
        lda OW
        beq @chk
        lda #3
        jsr CLOSE
        jsr scratch
        lda #14
        jsr rderr
        lda #3
        ldx DU
        ldy #3
        jsr openn
        lda #14
        jsr rderr
@chk    lda ENUM
        beq @copy
        lda #3
        jsr CLOSE
        lda #2
        jsr CLOSE
        lda ENUM
        cmp #63
        bne @werr
        jsr pstr
        !text "EXISTS", 13, 0
        inc NX
        rts
@werr   jsr pstr
        !text "WRITE ERROR ", 0
        jsr penum
        jsr pstr
        !text " ", 0
        jsr pemsg
        lda #13
        jsr CHROUT
        inc NR
        rts

@copy   lda #0
        sta BT
        sta BT+1
        sta BT+2
@chunk  jsr chunk
        clc
        lda BT
        adc RESN
        sta BT
        lda BT+1
        adc RESN+1
        sta BT+1
        lda BT+2
        adc #0
        sta BT+2
        lda #'.'
        jsr CHROUT
        lda #14
        jsr rderr
        lda RESEP
        ora RESWS
        bne @err
        lda RESRS
        and #$BF
        bne @err
        lda ENUM
        bne @err
        lda RESRS
        and #$40
        bne @fin                ; EOF: everything is copied
        lda STOPKEY
        cmp #$7F
        bne @chunk
        lda #1
        sta AB
        lda #MSTOP
        sta MK
        jmp @fail
@err    lda #0
        sta MK
        lda RESEP
        beq @e1
        lda #MCHAN
        sta MK
@e1     lda RESWS
        beq @e2
        lda #MWRITE
        sta MK
@e2     lda RESRS
        and #$BF
        beq @e3
        lda #MREAD
        sta MK
@e3     lda ENUM
        beq @fail
        lda #MDOS
        sta MK
        jmp @fail
@fin    lda #3
        jsr CLOSE
        lda #2
        jsr CLOSE
        lda #14
        jsr rderr
        lda ENUM
        beq @ok
        lda #MDOS
        sta MK
        jmp @fail
@ok     jsr pstr
        !text " OK ", 0
        lda BT
        sta NUM
        lda BT+1
        sta NUM+1
        lda BT+2
        sta NUM+2
        lda #0
        jsr pdec
        jsr pstr
        !text " BYTES", 13, 0
        inc NC
        rts
@fail   lda #3
        jsr CLOSE
        lda #2
        jsr CLOSE
        jsr pstr
        !text " ", 0
        jsr pmsg
        lda #13
        jsr CHROUT
        jsr scratch             ; remove the partial copy
        lda #14
        jsr rderr
        inc NR
        rts

; Copy one chunk (up to 2 KB) from logical file 2 to logical file 3 through the KERNAL.
; Results: RESN bytes copied, RESRS ST of the read, RESWS ST of the write, RESEP KERNAL error from CHKIN/CHKOUT (0 = none).
; A read ST of $40 (EOF) alone is normal: the last byte is valid and counted.
chunk   lda #0
        sta RESN
        sta RESN+1
        sta RESRS
        sta RESWS
        sta RESEP
        ldx #2
        jsr CHKIN
        bcc @a
        sta RESEP
        jmp CLRCHN
@a      lda #0
        sta STATUS              ; CHRIN returns CR without reading while ST <> 0
        sta PTR
        lda #>BUF
        sta PTR+1
@rd     jsr CHRIN
        ldy #0
        sta (PTR),y
        lda STATUS
        sta RESRS
        and #$BF
        bne @rdend              ; error: this byte is not valid, PTR stays
        inc PTR
        bne @b
        inc PTR+1
@b      lda RESRS
        bne @rdend              ; EOF: the byte is valid and counted
        lda PTR+1
        cmp #BUFEND
        bcc @rd
@rdend  jsr CLRCHN
        lda PTR
        sta END
        sta RESN
        lda PTR+1
        sta END+1
        sec
        sbc #>BUF
        sta RESN+1
        ora RESN
        bne @w
        rts                     ; nothing to write
@w      ldx #3
        jsr CHKOUT
        bcc @b2
        sta RESEP
        jmp CLRCHN
@b2     lda #0
        sta STATUS
        sta PTR
        lda #>BUF
        sta PTR+1
@wr     ldy #0
        lda (PTR),y
        jsr CHROUT
        inc PTR
        bne @c
        inc PTR+1
@c      lda PTR
        cmp END
        bne @wr
        lda PTR+1
        cmp END+1
        bne @wr
        jsr CLRCHN              ; UNLISTEN flushes the last byte
        lda STATUS
        sta RESWS
        rts

; ---------------------------------------------------------------------------------------------------------------------------------
; D: a whole 35-track disk, sector by sector, from unit SU to unit DU.
disk    jsr banner
        jsr pstr
        !text C_SRC, "COPY A WHOLE 1541 DISK, ALL 683 SECTORS", 13, "A .D64 IMAGE TO A FLOPPY OR A FLOPPY TO", 13, "A .D64 IMAGE (OR ANY TWO UNITS).", 13, 13, 0
        jsr askunits
        jsr openchans
        lda SU
        jsr isvd
        bne @sopen
        jsr pstr
        !text C_SRC, "IMAGE ON UNIT ", 0
        lda SU
        jsr pbyte0
        jsr pstr
        !text ", E.G. /GAMES/GAME.D64", 13, "(RETURN = THE MOUNTED ONE):", 13, C_NAME, 0
        jsr readtext
        lda #13
        jsr CHROUT
        lda INLEN
        beq @sopen
        jsr cmdbeg
        jsr cmdps
        !text "CD:", 0
        jsr cmdin
        ldx #15
        jsr sendcmd
        lda #15
        jsr rderr
        lda ENUM
        beq @sopen
        jmp dfail
@sopen  lda #2
        ldx SU
        jsr openbuf
        lda #15
        jsr rderr
        lda ENUM
        beq @r18
        jmp dfail
@r18    lda #18
        sta TRK
        lda #0
        sta SCT
        jsr readsec
        lda RFAIL
        bne @rbad
        lda ENUM
        beq @hdr
@rbad   jsr pstr
        !text C_TIME, "CANNOT READ TRACK 18 SECTOR 0", 13, 0
        jmp dfail
@hdr    ldx #0
@cp     lda BUF,x
        sta HBLK,x
        inx
        bne @cp
        jsr pstr
        !text C_SRC, "DISK ", C_NAME, 34, 0
        lda #0
        sta T1
@dn     ldx T1
        lda HBLK+$90,x
        cmp #$A0
        beq @dne
        jsr psafe
        inc T1
        lda T1
        cmp #16
        bcc @dn
@dne    jsr pstr
        !text 34, C_SRC, " ID ", C_NAME, 0
        lda HBLK+$A2
        jsr psafe
        lda HBLK+$A3
        jsr psafe
        lda #13
        jsr CHROUT
        lda HBLK+2              ; "A" and single-sided: a 1541 disk (a D71 says $80, a D81 has its header on track 40)
        cmp #$41
        bne @odd
        lda HBLK+3
        beq @dst
@odd    jsr pstr
        !text C_TIME, "TRACK 18 DOES NOT LOOK LIKE A 1541 DISK", 13, C_SRC, "COPY 35 TRACKS ANYWAY (Y/N)? ", C_NAME, 0
        jsr yesno
        bcs @dst
        jmp back
@dst    lda DU
        jsr isvd
        beq @j1486
        jmp @dreal
@j1486
        jsr pstr
        !text C_SRC, "NEW IMAGE ON UNIT ", 0
        lda DU
        jsr pbyte0
        jsr pstr
        !text ", E.G. GAME.D64", 13, "(RETURN = WRITE OVER THE MOUNTED ONE):", 13, C_NAME, 0
        jsr readtext
        lda #13
        jsr CHROUT
        lda INLEN
        beq @over
        jsr cmdbeg              ; unmount first (N: makes a new image only with nothing mounted); an error = nothing was
        jsr cmdps
        !text "CD:", 95, 0
        ldx #14
        jsr sendcmd
        lda #14
        jsr rderr
        jsr cmdbeg
        jsr cmdps
        !text "N:", 0
        jsr cmdin
        jsr cmdd64
        ldx #14
        jsr sendcmd
        lda #14
        jsr rderr
        lda ENUM
        bne @j1508
        jmp @dopen
@j1508
        jmp dfail
@over   jsr pstr
        !text C_SRC, "WRITE OVER THE IMAGE ON UNIT ", 0
        lda DU
        jsr pbyte0
        jsr pstr
        !text " (Y/N)? ", C_NAME, 0
        jsr yesno
        bcc @j1515
        jmp @dopen
@j1515
        jmp back
@dreal  jsr pstr
        !text C_SRC, "THE DISK IN UNIT ", 0
        lda DU
        jsr pbyte0
        jsr pstr
        !text " WILL BE OVERWRITTEN.", 13, 18, C_OPT, "F", 146, C_SRC, " FORMAT FIRST  ", 18, C_OPT, "W", 146, C_SRC, " JUST WRITE  ", 0
        jsr pstr
        !text 18, C_OPT, "Q", 146, C_SRC, " CANCEL", 13, 0
@fk     jsr getkey
        cmp #'Q'
        bne @f1
        jmp back
@f1     cmp #'W'
        beq @dopen
        cmp #'F'
        bne @fk
        jsr pstr
        !text C_TIME, "FORMATTING...", 13, 0
        jsr mkfmt
        ldx #14
        jsr sendcmd
        lda #14
        jsr rderr               ; the drive answers when the format is done
        lda ENUM
        beq @dopen
        jmp dfail
@dopen  lda #3
        ldx DU
        jsr openbuf
        lda #14
        jsr rderr
        lda ENUM
        beq @go
        jmp dfail
@go     jsr copydisk
        jsr getkey
        jmp back

; the error channel text (ENUM, ERRBUF) when there is one, then back to the menu after a key
dfail   lda ENUM
        beq @k
        jsr pstr
        !text C_TIME, "ERROR ", 0
        jsr penum
        lda #','
        jsr CHROUT
        jsr pemsg
        lda #13
        jsr CHROUT
@k      jmp waitback

; print A, a control character or a quote as "?"
psafe   pha
        and #$7F
        cmp #$20
        pla
        bcc @q
        cmp #34
        bne @o
@q      lda #'?'
@o      jmp CHROUT

; CMD = "N:NAME,ID" for a real drive: the source's disk name and ID (characters the command cannot carry as "-" / "0")
mkfmt   jsr cmdbeg
        jsr cmdps
        !text "N:", 0
        lda #0
        sta T1
@n      ldx T1
        lda HBLK+$90,x
        cmp #$A0
        beq @e
        jsr fsafe
        bcc @c
        lda #'-'
@c      jsr cmdadd
        inc T1
        lda T1
        cmp #16
        bcc @n
@e      lda T1
        bne @id
        lda #'-'
        jsr cmdadd
@id     lda #','
        jsr cmdadd
        ldx #0
@i      lda HBLK+$A2,x
        jsr fsafe
        bcc @ic
        lda #'0'
@ic     jsr cmdadd
        inx
        cpx #2
        bcc @i
        rts

; carry set when A cannot go into a disk name or ID of an N: command
fsafe   cmp #$A0
        beq @b
        pha
        and #$7F
        cmp #$20
        pla
        bcc @b
        ldy #fbadn-1
@l      cmp fbad,y
        beq @b
        dey
        bpl @l
        clc
        rts
@b      sec
        rts
fbad    !text ",:=*?", 34, 13
fbadn = * - fbad

; Copy the 683 sectors, track 1 to 35. RUN/STOP stops; a write error or a failed transfer ends the copy; read errors are counted and the
; sector is written as the drive gave it.
copydisk
        jsr drawmap
        lda #0
        sta NE
        sta NE+1
        lda tfirst
        sta TRK
@t      lda #0
        sta SCT
@s      jsr pstat
        lda THEME+4             ; this sector: "+" in the option colour
        sta CC
        jsr cellpos
        lda #$2B
        jsr cell
        jsr readsec
        lda RFAIL
        bne @rf
        lda RERR
        beq @w
        inc NE
        bne @w
        inc NE+1
@w      jsr writesec
        lda WFAIL
        beq @wok
        jmp @wf
@wok
        lda ENUM
        beq @j1655
        jmp @we
@j1655
        jsr markcell
        lda STOPKEY
        cmp #$7F
        bne @j1659
        jmp @stp
@j1659
        inc SCT
        ldx TRK
        lda SCT
        cmp spt-1,x
        bcc @s
        lda TRK
        inc TRK
        cmp tlast
        bcc @t
        jsr cmdbeg              ; the destination reads its new BAM
        jsr cmdps
        !text "I", 0
        ldx #14
        jsr sendcmd
        lda #14
        jsr rderr
        jsr pstat
        jsr row1
        jsr pstr
        !text C_TIME, "DONE, ", 0
        jsr pne
        jsr pstr
        !text " READ ERRORS", 0
        jmp @end
@rf     jsr row1
        jsr pstr
        !text C_TIME, "READ FAILED AT ", 0
        jmp @at
@wf     jsr row1
        jsr pstr
        !text C_TIME, "WRITE FAILED AT ", 0
        jmp @at
@stp    jsr row1
        jsr pstr
        !text C_TIME, "STOPPED AT ", 0
        jmp @at
@we     jsr row1
        jsr pstr
        !byte C_TIME, 0
        jsr penum
        lda #','
        jsr CHROUT
        jsr pemsg
        jsr pstr
        !text " AT ", 0
@at     lda TRK
        jsr pbyte0
        lda #'/'
        jsr CHROUT
        lda SCT
        jsr pbyte0
@end    jsr padrow
        clc
        ldx #0
        ldy #27
        jsr PLOT
        jsr pstr
        !text C_BAN, 18, "PRESS A KEY", 146, 0
        rts

; row 1: "8>9  TRACK 18 SECTOR  3  ERRORS 0"
pstat   jsr row1
        jsr pstr
        !byte C_NAME, 0
        lda SU
        jsr pbyte0
        lda #'>'
        jsr CHROUT
        lda DU
        jsr pbyte0
        jsr pstr
        !text C_TIME, "  TRACK ", 0
        lda TRK
        jsr pnum2
        jsr pstr
        !text " SECTOR ", 0
        lda SCT
        jsr pnum2
        jsr pstr
        !text "  ERRORS ", 0
        jsr pne
        jmp padrow

pne     lda NE
        sta NUM
        lda NE+1
        sta NUM+1
        lda #0
        sta NUM+2
        jmp pdec

pnum2   sta NUM
        lda #0
        sta NUM+1
        sta NUM+2
        lda #2
        jmp pdec

row1    clc
        ldx #1
        ldy #0
        jmp PLOT

; spaces up to column 38 (the 40th column would link the row with the next)
padrow  sec
        jsr PLOT
@l      cpy #39
        bcs @d
        lda #' '
        jsr CHROUT
        iny
        bne @l
@d      rts

; The sector map: rows 2-3 the track numbers (columns 4-38), rows 4-24 the sectors 0-20 ("." for each sector of the disk).
drawmap jsr banner
        lda THEME+5
        sta CC
        lda #1
        sta TRK
@t      lda TRK
        jsr dv10
        sta T1
        txa
        beq @sp
        ora #$30
        bne @w
@sp     lda #$20
@w      pha
        lda TRK
        clc
        adc #3
        tay
        pla
        ldx #2
        jsr cell
        lda T1
        ora #$30
        ldx #3
        jsr cell
        inc TRK
        lda TRK
        cmp #36
        bcc @t
        lda #0
        sta SCT
@s      lda SCT
        clc
        adc #4
        sta T2
        lda SCT
        jsr dv10
        sta T1
        txa
        beq @s1
        ora #$30
        bne @s2
@s1     lda #$20
@s2     ldx T2
        ldy #1
        jsr cell
        lda T1
        ora #$30
        ldy #2
        jsr cell
        lda #1
        sta TRK
@c      ldx TRK
        lda SCT
        cmp spt-1,x
        bcs @n                  ; no such sector on this track
        jsr cellpos
        lda #$2E
        jsr cell
@n      inc TRK
        lda TRK
        cmp #36
        bcc @c
        inc SCT
        lda SCT
        cmp #21
        bcc @s
        rts

; the cell of TRK/SCT: done (a ball in the name colour) or a read error (the last digit of its number, reverse, in the time colour)
markcell
        lda RERR
        bne @e
        lda THEME+6
        sta CC
        lda #$51
        bne @w
@e      lda THEME+3
        sta CC
        lda RERR
        jsr dv10
        ora #$B0
@w      pha
        jsr cellpos
        pla
        jmp cell

; X = row, Y = column of TRK/SCT
cellpos lda SCT
        clc
        adc #4
        tax
        lda TRK
        clc
        adc #3
        tay
        rts

; screen code A at row X, column Y, in colour CC (X and Y are kept)
cell    pha
        lda rowlo,x
        sta P2
        lda rowhi,x
        sta P2+1
        pla
        sta (P2),y
        lda P2+1
        clc
        adc #>(COLRAM-SCREEN)
        sta P2+1
        lda CC
        sta (P2),y
        rts

; A (< 100) -> X = tens, A = units
dv10    ldx #0
@l      cmp #10
        bcc @d
        sbc #10
        inx
        bne @l
@d      rts

rowlo
!for I, 0, 24 {
        !byte <(SCREEN + I * 40)
}
rowhi
!for I, 0, 24 {
        !byte >(SCREEN + I * 40)
}
spt     !byte 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 19, 19, 19, 19, 19, 19, 19, 18, 18, 18, 18, 18, 18, 17, 17, 17, 17, 17

; TRK/SCT of the source into BUF through buffer channel 2 ("U1:2,0,T,S"). RERR = the source's error number for it (the bytes come anyway),
; RFAIL = 1 when the 256 bytes did not arrive (a bus error, or the end of data before the last byte).
readsec lda #'1'
        ldx #'2'
        jsr mku
        ldx #15
        jsr sendcmd
        lda #15
        jsr rderr
        lda ENUM
        sta RERR
        lda #1
        sta RFAIL
        ldx #2
        jsr CHKIN
        bcs @x
        lda #0
        sta STATUS
        sta BI
@l      jsr CHRIN
        ldx BI
        sta BUF,x
        lda STATUS
        beq @n
        cmp #$40
        bne @x
        cpx #255
        bne @x
@n      inc BI
        bne @l
        lda #0
        sta RFAIL
@x      jmp CLRCHN

; BUF to TRK/SCT of the destination through buffer channel 3 ("B-P:3,0", the bytes, "U2:3,0,T,S"). WFAIL = 1 when the bytes did not
; go out; else ENUM = the destination's answer to U2.
writesec
        jsr cmdbeg
        jsr cmdps
        !text "B-P:3,0", 0
        ldx #14
        jsr sendcmd
        lda #1
        sta WFAIL
        ldx #3
        jsr CHKOUT
        bcs @x
        lda #0
        sta STATUS
        sta BI
@l      ldx BI
        lda BUF,x
        jsr CHROUT
        inc BI
        bne @l
        jsr CLRCHN              ; UNLISTEN sends the last byte
        lda STATUS
        bne @r
        lda #'2'
        ldx #'3'
        jsr mku
        ldx #14
        jsr sendcmd
        lda #14
        jsr rderr
        lda #0
        sta WFAIL
@r      rts
@x      jmp CLRCHN

; CMD = "U" A ":" X ",0," TRK "," SCT
mku     sta T1
        stx T2
        jsr cmdbeg
        lda #'U'
        jsr cmdadd
        lda T1
        jsr cmdadd
        lda #':'
        jsr cmdadd
        lda T2
        jsr cmdadd
        jsr cmdps
        !text ",0,", 0
        lda TRK
        jsr cmddec
        lda #','
        jsr cmdadd
        lda SCT
cmddec  jsr dv10
        pha
        txa
        beq @u
        ora #$30
        jsr cmdadd
@u      pla
        ora #$30
        jmp cmdadd

; open buffer channel A (logical file and secondary address) on unit X: OPEN A,X,A,"#"
openbuf sta T3
        stx T2
        jsr cmdbeg
        jsr cmdps
        !text "#", 0
        lda T3
        ldx T2
        ldy T3
        jmp openn

; ---------------------------------------------------------------------------------------------------------------------------------
; CMD building: cmdbeg empties it, cmdadd appends A (X kept), cmdps the string after the JSR, cmdin the input line, cmdd64 ".D64"
; unless CMD ends in it.
cmdbeg  lda #0
        sta CMDLEN
        rts

cmdadd  ldy CMDLEN
        cpy #CMDMAX
        bcs @f
        sta CMD,y
        inc CMDLEN
@f      rts

cmdps   pla
        sta P1
        pla
        sta P1+1
        lda #1
        sta CI
@l      ldy CI
        lda (P1),y
        beq @d
        jsr cmdadd
        inc CI
        bne @l
@d      lda CI
        clc
        adc P1
        tax
        lda P1+1
        adc #0
        pha
        txa
        pha
        rts

cmdin   lda #0
        sta CI
@l      ldy CI
        cpy INLEN
        bcs @d
        lda INBUF,y
        jsr cmdadd
        inc CI
        bne @l
@d      rts

cmdd64  ldy CMDLEN
        cpy #6
        bcc @add
        ldx #3
@c      dey
        lda CMD,y
        cmp d64s,x
        bne @add
        dex
        bpl @c
        rts
@add    ldx #0
@a      lda d64s,x
        jsr cmdadd
        inx
        cpx #4
        bcc @a
        rts
d64s    !text ".D64"

; send CMD and a CR to the command channel open as logical file X
sendcmd jsr CHKOUT
        bcs @e
        lda #0
        sta CI
@l      ldy CI
        cpy CMDLEN
        bcs @cr
        lda CMD,y
        jsr CHROUT
        inc CI
        bne @l
@cr     lda #13
        jsr CHROUT
@e      jmp CLRCHN

; ---------------------------------------------------------------------------------------------------------------------------------
; THEME = the TR menu's colour references from the third line of "!STATE" on a tdrive unit (all seven hex digits or none)
readtheme
        lda TD0
        bne @d
        lda TD1
        bne @d
        rts
@d      sta T2
        jsr cmdbeg
        jsr cmdps
        !text "!STATE", 0
        lda #4
        ldx T2
        ldy #4
        jsr openn
        ldx #4
        jsr CHKIN
        bcs @c
        lda #0
        sta STATUS
        lda #2
        sta T1
@sk     jsr CHRIN               ; skip the image and folder lines
        sta CH
        lda STATUS
        bne @c
        lda CH
        cmp #13
        bne @sk
        dec T1
        bne @sk
@h      jsr CHRIN
        sta CH
        lda STATUS
        and #$BF
        bne @c
        lda CH
        jsr hexv
        bcs @c
        ldx T1
        sta THN,x
        inx
        stx T1
        cpx #7
        bcs @ok
        lda STATUS
        beq @h
        bne @c
@ok     dex
@cp     lda THN,x
        sta THEME,x
        dex
        bpl @cp
@c      jsr CLRCHN
        lda #4
        jmp CLOSE

; hex digit A ('0'-'9', 'A'-'F') -> A, carry clear; carry set when it is none
hexv    sec
        sbc #'0'
        cmp #10
        bcc @ok
        sbc #'A'-'0'
        cmp #6
        bcs @b
        adc #10
@ok     clc
        rts
@b      sec
        rts

tfirst  !byte 1                 ; the tracks copied (teensyrom-tdrive's VICE test patches them to copy fewer)
tlast   !byte 35
THEME   !byte 0, 4, 4, 10, 7, 14, 13 ; the TR menu's colour references (its defaults until "!STATE" gives them): see C_BAN

; ---------------------------------------------------------------------------------------------------------------------------------
!if * > $2800 { !error "the program runs into its tables at $2800" }

NAMES   = $2800
NLEN    = NAMES + MAXF*16
TYP     = NLEN + MAXF
BLO     = TYP + MAXF
BHI     = BLO + MAXF
SEL     = BHI + MAXF
HDR     = SEL + MAXF
LINE    = HDR + 40
INBUF   = LINE + 64
ERRBUF  = INBUF + INMAX+2
CMD     = ERRBUF + 48
NAMBUF  = CMD + CMDMAX
SU      = NAMBUF + 17
DU      = SU + 1
NF      = DU + 1
SK      = NF + 1
NM      = SK + 1
NC      = NM + 1
NX      = NC + 1
NR      = NX + 1
AB      = NR + 1
OW      = AB + 1
IDX     = OW + 1
INLEN   = IDX + 1
T0      = INLEN + 1
T1      = T0 + 1
T2      = T1 + 1
T3      = T2 + 1
BL      = T3 + 1
BH      = BL + 1
LLEN    = BH + 1
Q1      = LLEN + 1
Q2      = Q1 + 1
TC      = Q2 + 1
HAVEHDR = TC + 1
CH      = HAVEHDR + 1
TMP     = CH + 1
TMPI    = TMP + 1
EI      = TMPI + 1
PI      = EI + 1
LI      = PI + 1
LN      = LI + 1
ENUM    = LN + 1
ERRLEN  = ENUM + 1
MK      = ERRLEN + 1
NAMLEN  = MK + 1
TYPC    = NAMLEN + 1
MODE    = TYPC + 1
CMDLEN  = MODE + 1
WID     = CMDLEN + 1
CNT     = WID + 1
PADC    = CNT + 1
RG      = PADC + 1
NUM     = RG + 1
BT      = NUM + 3
V       = BT + 3
LO      = V + 2
HI      = LO + 2
RESN    = HI + 2
RESRS   = RESN + 2
RESWS   = RESRS + 1
RESEP   = RESWS + 1
TD0     = RESEP + 1  ; the tdrive units (TD1 right after TD0)
TD1     = TD0 + 1
AGENT   = TD1 + 1  ; $80: the agent's registers (findmb)
SDV     = AGENT + 1  ; agscan: the number being probed
MW0     = SDV + 1  ; mcall: the wait count
MW1     = MW0 + 1
OC      = MW1 + 1
OB      = OC + 1
OT      = OB + 1
RLM     = OT + 1
CI      = RLM + 1
CC      = CI + 1
TRK     = CC + 1
SCT     = TRK + 1
RERR    = SCT + 1
RFAIL   = RERR + 1
WFAIL   = RFAIL + 1
BI      = WFAIL + 1
NE      = BI + 1
THN     = NE + 2
!if THN + 7 > $4000 { !error "the tables run past $3FFF" }
