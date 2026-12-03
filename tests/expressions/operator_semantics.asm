    ; Expression evaluation in SjASMPlus vs C++ comparison:
        ; Shared symbolic operators have the same relative precedence as in C++
        ; SjASMPlus and/or are bitwise aliases for &/|, not logical aliases as in C++
        ; not/xor match C++ aliases for !/^
        ; = is equality, not assignment
        ; SjASMPlus adds <? and >? between shifts and comparisons, and supports
        ; shl, shr and >>> in the shift group
        ; Logical && and || evaluate both operands
        ; True is intentionally -1 (an all-bit mask), not 1
        ; In both languages 2 & 3 == 3 groups as 2 & (3 == 3), but gives 2 here and 0 in C++

    ; Binary operators in the same group are consumed from left to right.
    ASSERT (20 - 6 - 3) == 11
    ASSERT (20 - 6 + 3) == 17
    ASSERT (48 / 4 / 3) == 4
    ASSERT (48 / 4 * 3) == 36
    ASSERT (29 % 10 mod 4 * 2) == 2
    ASSERT (64 >> 2 >> 1) == 8
    ASSERT (64 shr 2 shl 1) == 32
    ASSERT (3 << 2 shr 1 >>> 1) == 3
    ASSERT (8 <? 3 >? 5) == 5
    ASSERT (2 >? 8 <? 5) == 5
    ASSERT (1 < 2 < 0) == -1
    ASSERT (3 >= 3 <= 0 > -2) == -1
    ASSERT (3 = 3 == -1 != 0) == -1

    ; Associative chains still have to consume all operands and spellings.
    ASSERT ($F0 & $CC and $AA) == $80
    ASSERT ($F0 ^ $CC xor $AA) == $96
    ASSERT ($80 | $08 or $02) == $8A
    ASSERT (1 && 2 && -3) == -1
    ASSERT (1 && 2 && 0) == 0
    ASSERT (0 || 0 || -3) == -1

    ; Signed division truncates toward zero; the remainder follows the dividend.
    ASSERT (-7 / 3) == -2
    ASSERT (7 / -3) == -2
    ASSERT (-7 % 3) == -1
    ASSERT (7 mod -3) == 1

    ; Signed vs. zero-fill right shift at defined counts, including both ends.
    ASSERT (-8 >> 2) == -2
    ASSERT (-8 shr(2)) == -2
    ASSERT (-8 >>> 2) == $3FFFFFFE
    ASSERT (-1 >> 0) == -1
    ASSERT (-1 >>> 0) == -1
    ASSERT ($80000000 >> 31) == -1
    ASSERT ($80000000 >>> 31) == 1
    ASSERT ($7FFFFFFF >>> 31) == 0
    ASSERT (1 shl(31)) == $80000000

    ; Unary nesting and truncation; boolean results are full-width masks.
    ASSERT (!0) == -1
    ASSERT (not -2) == 0
    ASSERT (not !0) == 0
    ASSERT (~-2) == 1
    ASSERT (abs -7) == 7
    ASSERT (low high $1234) == $12
    ASSERT (high $1234 + 1) == $13
    ASSERT (low -1) == $FF
    ASSERT (high -1) == $FF
    ASSERT (u16 -1) == $FFFF
    ASSERT (pair(1 + 2, 4 << 1)) == $0308
    ASSERT ((2 < 3) & $A5) == $A5