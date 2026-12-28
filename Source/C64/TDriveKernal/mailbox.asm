; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Wes Biggs
;
; The TDrive KERNAL's mailbox: register layout, answer tokens and command numbers (tdrive/tdrive_io.h). MBX / WIN / MIO_ID /
; TD_DMA_LOAD may be set with -D (decimal) for a test bench. Constants only: including it emits no bytes.
!ifndef MBX {
MBX = $DE0A                 ; the Multi IO layout's spot (IOServices.h)
}
!ifndef MIO_ID {
MIO_ID = $DF38              ; Multi IO's descriptor: "TR" while Multi IO answers, then the running set (IOS_DescFill in IOServices.h)
}
MIO_T    = $54              ; "T" ($DF38)
MIO_R    = $52              ; "R" ($DF39)
!ifndef TD_DMA_LOAD {
TD_DMA_LOAD = 1             ; 0: no DMA requests: LOAD asks for window blocks only (FLOAD_BLK), SAVE sends window blocks only, VERIFY takes
                            ; the stock path, as in the upstream TeensyROM build (teensyrom-tdrive docs/DESIGN.md 49, 51)
}
!ifndef WIN {
WIN = $DF80                 ; 128-byte IO2 window: file names and data blocks
}
WINSZ    = 128              ; VIO_WIN in tdrive/tdrive_io.h
MBX_CMD  = MBX+0
MBX_ARG  = MBX+1
MBX_DATA = MBX+2
MBX_STAT = MBX+3
MBX_ST   = MBX+4
MBX_LEN  = MBX+5
STAT_OK      = $5A      ; answer tokens: exact values, so a misread can't pass for "done"
STAT_NOTMINE = $A5
STAT_SCAN    = $3C      ; "scan the serial bus first, then send this command again" (only ever answered to a LISTEN, TALK, fast LOAD / SAVE open)

ST       = $90

C_LISTEN = 1
C_TALK   = 2
C_SECOND = 3
C_TKSA   = 4
C_CIOUT  = 5
C_ACPTR  = 6
C_UNLSN  = 7
C_UNTLK  = 8
C_FLOAD_OPEN  = 9
C_FLOAD_BLK   = 10
C_FSAVE_OPEN  = 11
C_FSAVE_BLK   = 12
C_FSAVE_CLOSE = 13
C_SCAN   = 14
C_FREE   = 15
C_MENU   = 16
C_FLOAD_DMA = 17
C_FSAVE_DMA = 18
C_FVERIFY_OPEN = 19
