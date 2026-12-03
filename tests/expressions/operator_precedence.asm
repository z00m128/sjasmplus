    ; Tightest to loosest, one boundary at a time. Choose operands for which
    ; reversing the precedence changes the result.

    ; Unary before multiplicative.
    ASSERT (~2 * 3) == -9
    ASSERT (3 * ~2) == -9

    ; Multiplicative before additive.
    ASSERT (2 * 3 + 4) == 10
    ASSERT (2 + 3 * 4) == 14
    ASSERT (2 * (3 + 4)) == 14

    ; Additive before shift, including the keyword spellings.
    ASSERT (2 + 3 << 1) == 10
    ASSERT (2 << 1 + 1) == 8
    ASSERT (2 + 3 shl 1) == 10
    ASSERT (32 shr 1 + 2) == 4
    ASSERT ((2 << 1) + 1) == 5

    ; Shift before min/max.
    ASSERT (8 >> 1 >? 3) == 4
    ASSERT (3 <? 8 >> 1) == 3

    ; Min/max before relational comparison.
    ASSERT (2 >? 5 < 3) == 0
    ASSERT (3 < 2 >? 5) == -1

    ; Relational comparison before equality.
    ASSERT (2 < 3 == -1) == -1
    ASSERT (0 == 2 < 3) == 0

    ; Equality before bitwise AND: parenthesize a mask before comparing it.
    ASSERT (3 == 3 & 2) == 2
    ASSERT (2 & 3 == 3) == 2
    ASSERT (3 == 3 and 2) == 2
    ASSERT (2 & (3 == 3)) == 2
    ASSERT ((2 & 3) == 3) == 0

    ; Bitwise AND before XOR, XOR before OR.
    ASSERT (6 & 3 ^ 1) == 3
    ASSERT (4 ^ 6 & 3) == 6
    ASSERT (4 xor 6 and 3) == 6
    ASSERT (6 ^ 3 | 2) == 7
    ASSERT (2 | 3 ^ 2) == 3
    ASSERT (2 or 3 xor 2) == 3

    ; Bitwise OR before logical AND, logical AND before logical OR.
    ASSERT (2 | 0 && 0) == 0
    ASSERT (0 && 0 | 2) == 0
    ASSERT (1 || 0 && 0) == -1
    ASSERT (0 && 0 || 1) == -1
    ASSERT ((1 || 0) && 0) == 0