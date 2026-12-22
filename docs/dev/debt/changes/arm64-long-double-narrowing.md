# libSceLibcInternal

## add Functional

- On arm64 a translated title reaches the [libSceLibcInternal exports that take or return a `long double`](../../../core/libs/prx/libSceLibcInternal/ExtendedPrecision.cpp) (libSceLibcInternal) through the native-arm64 translator's generated calling plans, which narrow each argument from the console's 80-bit format (64-bit mantissa) to double (53-bit) and widen the result back, though the exports themselves compute in the 80-bit format. Results can differ from a console in the low 11 mantissa bits, and values outside the double range become infinities or zeros. Affected: `_LAtan`, `_LDtento`, `_LErfc`, `_LHypot`, `_LLogpoly`, `_LPow`, `_LQuadph`, `_LSincos`, `_LTan`, `_LTgamma`, `_LRint`, `_LXp_addh`, `_LXp_getw`, `_LXp_mulh`, `_LXp_setw`, `_WStoldx`, `_XLgamma` and both `money_put::put` for `long double`. Closes when: the plans pass the 16-byte value in a register pair and complex values by reference.
