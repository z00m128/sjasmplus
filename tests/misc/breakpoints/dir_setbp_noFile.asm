    DEVICE NONE
    BPLIST "dir_setbp_noFile.exp" zesarux  ; not in DEVICE mode

    DEVICE ZXSPECTRUM48
    BPLIST "" invalid_type  ; empty filename, invalid type

    SETBREAKPOINT $     ; bpfile-ok ; warning suppressed
    SETBREAKPOINT $     ; warning about no file
    BPLIST "dir_setbp_noFile.asm/breakpoints.exp" fuse ; a regular file cannot be the parent directory
