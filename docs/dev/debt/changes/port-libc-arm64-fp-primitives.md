# libc

## add Functional

- [GuestCpu](../../../core/libs/prx/libc/include/GuestCpu.hpp) on arm64 maps the SSE control word onto FPCR and FPSR. The exception masks always read as set and clearing one is ignored, so an unmasked exception never traps. Flush-to-zero and denormals-are-zero are one FPCR bit: setting either sets both, and both read back. Closes when: the masks reach FPCR's trap enables and the two modes are kept apart.
- [GuestCpu](../../../core/libs/prx/libc/include/GuestCpu.hpp) on arm64 keeps the x87 control and status words as two values per thread that no arithmetic reads or writes: precision control and x87 rounding have no effect, and `X87Scale` scales in double precision and leaves its flags in FPSR. Closes when: the translator's x87 state is the one these functions read and write.
