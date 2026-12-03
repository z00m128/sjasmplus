    DEVICE ZXSPECTRUM48
    SETBP 0x1234                  ; the breakpoint file is ready before BPLIST

    BPLIST "dir_setbp.exp" zesarux  ; valid breakpoints file
    setbp 0xBCDE
    ORG $2345
    SETBP       ; default = "$"

    BPLIST "dir_setbp.exp" unreal

    ; value truncating warnings
    .SETBP 0x10000
    .setbp -1

    ; syntax error test
    SETBP &

    SETBP   "conditions not supported yet"
