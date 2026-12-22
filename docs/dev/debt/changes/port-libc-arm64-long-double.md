# libc

## add Functional

- On arm64 the `long double` exports compute with [X87LongDouble](../../../core/libs/prx/libc/include/X87LongDouble.hpp), the console's 80-bit x87 format over Berkeley SoftFloat 3e, under the per-thread x87 precision and rounding control, with the x87 status flags and the x87 rules for unsupported encodings. Two differ: [lgammal](../../../core/libs/prx/libc/src/MathGamma.cpp) below 130 in magnitude and [tgammal](../../../core/libs/prx/libc/src/Math.cpp) go through the host's double `lgamma` and `tgamma` (53 bits), where x86-64 uses the host's 80-bit functions; for `tgammal` that is what FreeBSD 11's own `tgammal` does. Each operation is a SoftFloat call, slower than an x87 instruction. Closes when: both follow the console's 80-bit code.
- On arm64 outside macOS the narrow scanner ([Formatting.cpp](../../../core/libs/prx/libc/src/Formatting.cpp)) throws not-implemented for a stored `L` floating conversion read from a stream: the host's `fscanf` would write a double, and the stream path has no text to parse again. Closes when: stream fields are collected as on macOS.
