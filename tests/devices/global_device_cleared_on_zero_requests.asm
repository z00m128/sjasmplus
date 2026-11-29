    ; A single DEVICE on pass 1 becomes the global device for pass 2.
    IF 1 == __PASS__
        DEVICE ZXSPECTRUM48
    ENDIF

    ; With no DEVICE requests on pass 2, pass 3 should start without a device.
    IF 3 == __PASS__
        ORG $8000
        DISP $9000
            ASSERT -1 == $$$$
        ENT
    ENDIF