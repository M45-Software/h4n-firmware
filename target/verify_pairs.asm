; SPDX-License-Identifier: MIT
; C55x large model. AC0 is the byte-swapped running CRC, XAR0 the SD
; words, T0 the repeat count and XAR1 the start of lut[4][256].
; Only caller-save registers are used. Leave interrupts enabled.
    .mmregs
    .def _verify_pairs
    .text
_verify_pairs:
    MOV T0, BRC0
    AMAR *AR1, XAR2
    AMAR *+AR2(#512)
    AMAR *AR1, XAR3
    AMAR *+AR3(#1024)
    AMAR *AR1, XAR4
    AMAR *+AR4(#1536)
    ; Each table entry is two words. Index via T0 so the XAR bases
    ; (including their page bits) never change inside the loop.
    RPTB end_crc-1
    MOV AC0,T1
    XOR *AR0+,T1,AC3
    || MOV HI(AC0),T1
    XOR *AR0+,T1,AC2
    ; Fold the low bytes with rows 1 and 3, then the high bytes
    ; with rows 0 and 2. The XORs overlap the next offset shifts.
    SFTL AC3,#1,AC1
    AND #510,AC1,T0
    MOV dbl(*AR2(T0)),AC0
    || SFTL AC2,#1,AC1
    AND #510,AC1,T0
    MOV dbl(*AR4(T0)),AC1
    BFXTR #0xff00,AC3,T0
    XOR AC1,AC0
    || SFTL T0,#1
    MOV dbl(*AR1(T0)),AC1
    BFXTR #0xff00,AC2,T0
    XOR AC1,AC0
    || SFTL T0,#1
    MOV dbl(*AR3(T0)),AC1
    XOR AC1,AC0
end_crc:
    RET
