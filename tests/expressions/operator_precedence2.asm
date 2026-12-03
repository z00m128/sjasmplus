    ; Companion to operator_precedence.asm: exercise individual spellings at
    ; the group boundaries, not only the representative operators used there.

    ; Prefix operators must not absorb a following binary operator. Unary +
    ; and - alone give the same result either way here; LOW exposes the bound.
    ASSERT (!1 * 0) == 0
    ASSERT (not 1 * 0) == 0
    ASSERT (low +$FF * 2) == $1FE
    ASSERT (low -1 * 2) == $1FE
    ASSERT (low $FF * 2) == $1FE
    ASSERT (high $FF * 2) == 0
    ASSERT (abs -7 * -3) == -21
    ASSERT (u16 $FFFF * 2) == $1FFFE

    ; Nested prefixes apply inside out. Parentheses can change their scope.
    ASSERT (!~0) == 0
    ASSERT (~!0) == 0
    ASSERT (not low $100) == -1
    ASSERT (low not $100) == 0
    ASSERT (-low $101) == -1
    ASSERT (low -$101) == $FF
    ASSERT (low (+$FF * 2)) == $FE
    ASSERT (not (1 * 0)) == -1

    ; Division, both remainder spellings, and subtraction at either boundary.
    ASSERT (24 / 3 + 1) == 9
    ASSERT (2 + 24 / 3) == 10
    ASSERT (17 % 5 + 1) == 3
    ASSERT (4 + 17 % 5) == 6
    ASSERT (17 mod 5 + 1) == 3
    ASSERT (4 + 17 mod 5) == 6
    ASSERT (20 - 3 * 4) == 8
    ASSERT (3 * 4 - 2) == 10
    ASSERT (8 - 3 << 1) == 10
    ASSERT (24 >> 3 - 1) == 6
    ASSERT (-8 >>> 1 + 1) == $3FFFFFFE

    ; Every shift spelling binds more tightly than min/max.
    ASSERT (2 << 1 >? 3) == 4
    ASSERT (2 shl 1 >? 3) == 4
    ASSERT (16 shr 1 >? 3) == 8
    ASSERT (16 >>> 1 >? 3) == 8
    ASSERT (3 <? -8 >>> 1) == 3

    ; Both min/max operators and all four relational operators share their
    ; respective groups. A comparison yields -1 or 0, not 1 or 0.
    ASSERT (2 <? 5 < 3) == -1
    ASSERT (3 > 2 >? 5) == 0
    ASSERT (3 <= 2 >? 5) == -1
    ASSERT (3 >= 2 >? 5) == 0
    ASSERT (0 > 2 == 0) == -1
    ASSERT (0 <= 3 == 0) == 0
    ASSERT (2 >= 3 == -1) == 0
    ASSERT (2 < 3 = -1) == -1
    ASSERT (-2 < 3 != -1) == 0
    ASSERT (3 = 3 & 2) == 2
    ASSERT (3 != 1 & 2) == 2

    ; Mix keyword and symbolic spellings across the bitwise boundaries.
    ASSERT (6 and 3 ^ 1) == 3
    ASSERT (6 & 3 xor 1) == 3
    ASSERT (6 xor 3 | 2) == 7
    ASSERT (6 ^ 3 or 2) == 7
    ASSERT (2 or 0 && 0) == 0