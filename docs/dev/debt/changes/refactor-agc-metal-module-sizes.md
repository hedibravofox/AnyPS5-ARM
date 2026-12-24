# libSceAgcDriver

## change [`APS5_SKIP_REFUSED_DRAWS`]

- [`APS5_SKIP_REFUSED_DRAWS`](../../../core/libs/prx/libSceAgcDriver/Execution/src/Driver/Draw/DrawCapture.cpp) (libSceAgcDriver) drops a draw whose graphics stage the recompiler refuses instead of failing the queue, so the frame lacks that draw, and the stage is compiled and refused again at each such draw. [`APS5_SKIP_REFUSED_DISPATCHES`](../../../core/libs/prx/libSceAgcDriver/Execution/src/Driver/Dispatch/Dispatch.cpp) drops every later dispatch of a compute shader refused while preparing, capturing or recompiling, so what it writes is missing; a refusal while recording the dispatch still fails. `APS5_MAX_COMPUTE_WORDS` refuses a compute shader by the size of its module, Metal text where it has one: Gran Turismo 7's (PPSA01317) table-call shaders reach 3.7 to 3.9 million SPIR-V words, which amdvlk (RX 9070) compiles for over an hour each, and their disk cache key, read from guest memory, can change between runs.
