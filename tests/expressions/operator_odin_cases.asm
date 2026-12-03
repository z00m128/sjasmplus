    ; Expression cases adapted from Odin's expr.s tests. Check source-level
    ; results here, not Odin's token stream, buffer limits or 24-bit width.

    ; Mixed chains, roughly tightest to loosest and then the reverse.
    ; The first chain uses +17 instead of Odin's +7 to avoid a negative left
    ; operand for << in the C++17 evaluator.
    ASSERT (~4 * 10 / 2 mod 10 + 17 - 9 << 2 >> 1 & 4 | 28 ^ 8) == 20
    ASSERT (4 ^ 12 | $FFBF & 52 >> 1 << 2 - 9 + 7 mod 10 / 3 * 5) == $98

    ; Explicit grouping that cuts across the ordinary precedence ladder.
    ASSERT (~(-(4 * (11 / (42 mod (11 + (7 - (1 << (25 >> (3 & (5 | (28 ^ 10)))))))))))) == 19
    ASSERT (((3 - 1) - (2 - 9)) * (303 - (404 - 808)) * ((1 << 5) + 13)) == 286335

    ; Do not truncate intermediate results to 16 bits.
    ASSERT ($8080 + $9090) == $11110
    ASSERT ($8041 << 4 | $2142 << 4) == $A1430
    ASSERT ($82C1 << 4 & $A343 << 4) == $82410
    ASSERT ($82C1 << 4 ^ $A343 << 4) == $21820
    ASSERT ($0111 * $8101) == $899211
    ASSERT (($7654 << 8) / 3) == $277155
    ASSERT (($7654 << 8) mod ($1234 << 8)) == $91C00
    ASSERT (-$2000 >> 10) == -8

    ; These used to stress Odin's fixed buffers; here they check long chains
    ; and nested right operands without assuming an evaluator implementation.
    ASSERT (+1+2+3+4+5+6+7+8+9+0+1+2+3+4+5+6+7+8+9+0+1+2+3+4+5+6+7+8+9+0+1) == 136
    ASSERT (1+(1|$AAAA&$FFFF<<0+1*(1|8&1<<9-1*(2|4&1<<0+1*(2|1&0<<0+1*2))))) == $AA02