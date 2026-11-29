    ; A single DEVICE on pass 1 becomes the global device for pass 2.
    IF 1 == __PASS__
        DEVICE ZXSPECTRUM48
    ENDIF

    ; Multiple DEVICE requests on pass 2 cancel global device into pass 3.
    IF 2 == __PASS__
        DEVICE ZXSPECTRUM48
        DEVICE ZXSPECTRUM128
    ENDIF

    ; Pass 3 should start without an active device.
    IF 3 == __PASS__
        ORG $8000
        DISP $9000
            ASSERT -1 == $$$$
        ENT
    ENDIF