; MIT License
; 
; Copyright (c) 2026 Travis Smith
; 
; Permission is hereby granted, free of charge, to any person obtaining a copy of this software 
; and associated documentation files (the "Software"), to deal in the Software without 
; restriction, including without limitation the rights to use, copy, modify, merge, publish, 
; distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom 
; the Software is furnished to do so, subject to the following conditions:
; 
; The above copyright notice and this permission notice shall be included in all copies or 
; substantial portions of the Software.
; 
; THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING 
; BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND 
; NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, 
; DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, 
; OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

SetValColumn = 29   ;Column for TR setting values

TRSettings:
   jsr CommonInit ;print banner and common keys/page#

   lda #<MsgTRSettings
   ldy #>MsgTRSettings
   jsr PrintString 

;print kernal file name:
   lda #rCtlMakeKernalStrWAIT
   ldx #11 ;row
   ldy #2 ;col
   jsr PrintFileName
   
;print REU file name:
   lda #rCtlMakeREUStrWAIT
   ldx #13 ;row
   ldy #2 ;col
   jsr PrintFileName


!macro MultiIOField .row, .col {   ;print the next field of the selected serial string at row/col
   ldx #.row
   ldy #.col
   clc
   jsr SetCursor
   jsr PrintSerialStringLoaded
}

ShowTRSettings:
   lda TblEscC+EscNameColor
   sta $0286  ;set text color

   ldx #5  ;row Special IO
   ldy #19 ;col
   clc
   jsr SetCursor
   lda #rsstNextIOHndlrName
   jsr PrintSerialString

   ;rows 6-9: the Multi IO set. rsstMultiIO holds eight fields, each ending in a 0: the state of each service h-n
   ;(On, Off, or -- where it can't fit) and then the MIDI type (o). Print each field next to its key in turn.
   lda #rsstMultiIO
   sta rwRegSerialString+IO1Port   ;selects message and resets to start of string
   +MultiIOField 6, 15  ;h MIDI
   +MultiIOField 7, 15  ;i SwiftLink
   +MultiIOField 8, 15  ;j REU
   +MultiIOField 9, 15  ;k GeoRAM
   +MultiIOField 6, 36  ;l USB Mouse
   +MultiIOField 7, 36  ;m TDrive KERNAL
   +MultiIOField 8, 36  ;n TDrive Agent
   +MultiIOField 9, 27  ;o MIDI type

   ldx #15 ;row Host Serial Control
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2HostSerCtlMask  ;already shifted to be 2x the value 0-2
   tax
   lda TblMsgHostSerCtl,x
   ldy TblMsgHostSerCtl+1,x
   jsr PrintString

   ldx #16 ; Alt button action
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2AltBtnActionMask  
   lsr ; knowledge of value location in bitfield
   lsr
   ;lsr only two (3r+1l) to end up at 2x the value
   tax
   lda TblMsgAltBtnAction,x
   ldy TblMsgAltBtnAction+1,x
   jsr PrintString
   
   ldx #17  ;row Joy 2 Speed
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults+IO1Port
   ;and #rpudJoySpeedMask ;no need, upper 4 bits
   lsr
   lsr
   lsr
   lsr
   jsr PrintIntByte
   lda #' '  ;clear residual digits
   jsr SendChar

   ldx #18 ;row Show Extension
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults+IO1Port
   and #rpudShowExtension  
   jsr PrintOnOff
   
   ldx #19 ;row Ext Reset Detect
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults3+IO1Port
   and #rpud3ResetDetectDisable  
   eor #rpud3ResetDetectDisable  ;invert to show enabled (not disabled)
   jsr PrintOnOff

   ldx #20 ;row RR/FC3-101% TR+ REU
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults3+IO1Port
   and #rpud3FreezerREUDisable
   eor #rpud3FreezerREUDisable  ;invert to show enabled (not disabled)
   jsr PrintOnOff


WaitTRSettingsKey:
   jsr DisplayTime   
   jsr GetIn    
   beq WaitTRSettingsKey

+  cmp #'a'  ;Special IO Increment
   bne +
   ;inc rwRegNextIOHndlr+IO1Port ;inc causes Rd(old),Wr(old),Wr(new)   sequential writes=bad for waiting function
   ldx rwRegNextIOHndlr+IO1Port
   inx
   stx rwRegNextIOHndlr+IO1Port ;TR code will roll-over overflow
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'A'  ;Special IO Decrement
   bne +
   ;dec rwRegNextIOHndlr+IO1Port ;dec causes Rd(old),Wr(old),Wr(new)   sequential writes=bad for waiting function
   ldx rwRegNextIOHndlr+IO1Port
   dex
   stx rwRegNextIOHndlr+IO1Port ;TR code will roll-over underflow
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'h'  ;h-n: switch a service of the Multi IO set, bits 0-6 of RegMultiIOBits (MIDI ... TDrive Agent)
   bcc +
   cmp #'n'+1
   bcs +
   sec
   sbc #'h'
   tay
   lda #1
-  dey
   bmi ++
   asl
   bne - ;always
++ sta wRegMultiIOToggle+IO1Port ;TR code refuses a service that can't fit, and selects Multi IO
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'o'  ;the Multi IO set's MIDI type: the next one that fits
   bne +
   sta wRegMultiIOMIDINext+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'b'  ;Choose Serial control device
   bne +
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2NFCEnabled
   beq ++ ;skip if not NFC
   ;disable Special IO if enabling NFC:
   ldx #IOH_None 
   stx rwRegNextIOHndlr+IO1Port
   jsr WaitForTRWaitMsg
   ldx #rpud2TRContEnabled ;TRCont is next
   jmp Updrpud2
++ lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2TRContEnabled
   beq ++ ;skip if not TR Control interface
   ldx #0 ;none is next
   jmp Updrpud2
++ ;not NFC or TRCont, currently none
   ldx #rpud2NFCEnabled ;NFC is next
Updrpud2
   stx smcNewscd+1;x reg contains new serial control device
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2HostSerCtlMaskInv ;preserve the other bits
smcNewscd
   ora #0
   sta rwRegPwrUpDefaults2+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  
   
+  cmp #'c'  ;Choose Alt button action
   bne +
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2AltBtnActionMask
   lsr ; knowledge of value location in bitfield
   lsr   
   lsr   
   tax
   inx 
   txa
   cmp #NumAltButtons
   bne ++
   lda #0
++ asl
   asl
   asl
   sta smcNewAltBtnActionVal+1
   ;update the reg val and write it back
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2AltBtnActionMaskInv  
smcNewAltBtnActionVal
   ora #0
   sta rwRegPwrUpDefaults2+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'d'  ;Joystick 2 Speed Increment
   bne +
   lda rwRegPwrUpDefaults+IO1Port
   clc
   adc #$10
   sta rwRegPwrUpDefaults+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'D'  ;Joystick 2 Speed Decrement
   bne +
   lda rwRegPwrUpDefaults+IO1Port
   sec       ;set to subtract without carry
   sbc #$10   
   sta rwRegPwrUpDefaults+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'e'  ;Show File Extensions
   bne +
   lda rwRegPwrUpDefaults+IO1Port
   eor #rpudShowExtension
   sta rwRegPwrUpDefaults+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'f'  ;External Reset Detect
   bne +
   lda rwRegPwrUpDefaults3+IO1Port
   eor #rpud3ResetDetectDisable
   sta rwRegPwrUpDefaults3+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'g'  ;RR/FC3-101% TR+ REU
   bne +
   lda rwRegPwrUpDefaults3+IO1Port
   eor #rpud3FreezerREUDisable
   sta rwRegPwrUpDefaults3+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings

;+  cmp #'f'  ;Reboot TeensyROM
;   bne +
;   lda #139  ; 155 default minus bit 4
;   sta $d011   ;blank the display   
;   lda #rCtlRebootTeensyROM 
;   sta wRegControl+IO1Port
;   ;no need to wait, TR/C64 will be rebooting...
;   jmp WaitTRSettingsKey  
   
+  jsr CheckCommonKeys ;won't return if page changed or exit
   jmp WaitTRSettingsKey   
   
   
MsgTRSettings:
   !tx EscC,EscSourcesColor, ChrRvsOn, " Config: TeensyROM General ", ChrReturn, ChrReturn
   
   !tx EscC,EscTimeColor,  " Emulation Selections:", ChrReturn
   !tx EscC,EscArgSpaces+2, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "a/A", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "Special IO:", ChrReturn
   ;rows 6-9: the Multi IO set; states printed at cols 15 and 36 (MIDI type at 27) from rsstMultiIO
   !tx EscC,EscArgSpaces+1, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "h", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "      MIDI:", EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "l", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "    USB Mouse:", ChrReturn
   !tx EscC,EscArgSpaces+1, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "i", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, " SwiftLink:", EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "m", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "TDrive KERNAL:", ChrReturn
   !tx EscC,EscArgSpaces+1, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "j", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "       REU:", EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "n", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, " TDrive Agent:", ChrReturn
   !tx EscC,EscArgSpaces+1, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "k", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "    GeoRAM:", EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "o", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "MIDI:", ChrReturn

   !tx EscC,EscSourcesColor,  "  Kernal replace file: ('K' to sel)", ChrReturn, ChrReturn
   !tx EscC,EscSourcesColor,  "  REU Pre-load/save file: ('R' to sel)", ChrReturn, ChrReturn
   ;                           1234567890123456789012345678901234567890

   !tx EscC,EscTimeColor,  " User Interface/other:", ChrReturn
   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "b",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, " USB Host Serial Dev:", ChrReturn
   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "c",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "  TR+ Alt Btn Action:", ChrReturn
   !tx EscC,EscArgSpaces+2, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "d/D", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "     Joystick2 Speed:", ChrReturn
   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "e",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "Show File Extensions:", ChrReturn
   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "f",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "TR+ Ext Reset Detect:", ChrReturn   
   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "g",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "RR/FC3-101/SS TR+REU:", ChrReturn
   ;!tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "f",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "Reboot TeensyROM" , ChrReturn
   !tx 0 

TblMsgHostSerCtl: ;must match RegPowerUpDefaultMasks2 bits
   !word MsgHostSerCtlNone
   !word MsgHostSerCtlNFC
   !word MsgHostSerCtlController
MsgHostSerCtlNone:
   !tx "None  ", 0
MsgHostSerCtlNFC:
   !tx "NFC   ", 0
MsgHostSerCtlController:
   !tx "TRCont", 0

TblMsgAltBtnAction: ;must match rpud2AltBtnActionMask order and NumAltButtons qty
   !word MsgAltBtnActionAutoLaunch
   !word MsgAltBtnActionPause
   !word MsgAltBtnActionTRMenu
   !word MsgAltBtnActionRebootTR
   !word MsgAltBtnActionNone
MsgAltBtnActionAutoLaunch:
   !tx "AutoLaunch", 0
MsgAltBtnActionPause: 
   !tx "Pause/Unp ", 0
MsgAltBtnActionTRMenu:
   !tx "TR Menu   ", 0
MsgAltBtnActionRebootTR:
   !tx "Reboot TR ", 0
MsgAltBtnActionNone:
   !tx "None      ", 0
