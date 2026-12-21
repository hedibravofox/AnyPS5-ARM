# libc

## add Functional

- [GuestCpu](../../../core/libs/prx/libc/include/GuestCpu.hpp) on arm64 maps the SSE control word onto FPCR and FPSR. The exception masks always read as set and clearing one is ignored, so an unmasked exception never traps. Flush-to-zero and denormals-are-zero share FPCR's one flush bit, which flushes inputs and results alike. GuestCpu remembers per thread which of the two was set, so MXCSR reads back as written and `DenormalsAreZero` answers for denormals-are-zero alone, but host arithmetic under flush-to-zero alone also flushes its inputs, and after translated code loads MXCSR (writing FPCR itself) a set flush bit reads back as both modes. Closes when: the masks reach FPCR's trap enables and the translator's MXCSR load and store go through GuestCpu.
- [GuestCpu](../../../core/libs/prx/libc/include/GuestCpu.hpp) on arm64 keeps the x87 control and status words as two values per thread that no arithmetic reads or writes: precision control and x87 rounding have no effect, and `X87Scale` scales in double precision and leaves its flags in FPSR. Closes when: the translator's x87 state is the one these functions read and write.
