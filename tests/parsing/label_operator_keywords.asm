    IFUSED xor          ; since v1.24.2 the operator keywords are not reserved as "used" labels any more
        ASSERT 0
    ENDIF

module1.not:            ; bypassing detection of keyword by using prefix "module1." - accepted deficiency in detection implementation
    MODULE module1
        ASSERT exist(not)       ; usage of reserved keyword doesn't warn, only definition may
    ENDMODULE

    MODULE module2      ; test keyword detection inside module
not:
NOT:
@low:
Not:        ; valid, not a keyword (capitalized)
.not:       ; valid, not a keyword (local label)
    ENDMODULE
!NOT:                   ; detection of keyword should work also with @/! control prefixes

    DUP 3, mod          ; DUP should warn about keyword only once
        ASSERT @mod < 3
    EDUP

    MODULE xor          ; module names are checked too
    ENDMODULE

    STRUCT and          ; structure type also defines a size symbol
field   BYTE
xor     BYTE            ; member names are only used qualified, no warning
    ENDS

shl:    and             ; instance label warns, use of structure type does not
    ASSERT 2 == @and
    ASSERT 1 == and.xor
    ASSERT 1 == shl.xor - @shl

    LUA ALLPASS
        assert(sj.insert_label("u16", 123))
    ENDLUA
    ASSERT 123 == @u16
