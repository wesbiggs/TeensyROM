; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Wes Biggs
;
; TDrive KERNAL (ACME 0.97): the patches IOH_TDrive.c lays over the C64's own 901227-03 KERNAL (TD_KernalPatchApply) when Multi IO
; runs TDrive KERNAL. tools/build-tdrive-kernal.mjs writes tdrive/td_kpatch.h from this build. No Commodore ROM is read or stored:
; each patch block is assembled at its own address, P_XXXX to P_XXXX_end, and only those bytes go into the table. Until they moved
; here these were teensyrom-tdrive's patches/*.s (ca65); this port assembles to the same table. That repository still builds the
; whole KERNAL image (it needs the stock ROM) and runs it in VICE.
!cpu 6502

!source "mailbox.asm"
!source "tdrive.asm"
!source "tdbanner.asm"
