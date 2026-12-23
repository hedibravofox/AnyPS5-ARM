# libSceLibcInternal

## add Functional

- On arm64 [makecontext](../../../core/libs/prx/libSceLibcInternal/UserContext.cpp) (libSceLibcInternal) reads its variadic start arguments from the running translated guest call through the translator runtime's `aps5_guest_va_start`, and throws not-implemented when host code calls it. Closes when: host callers of guest variadic exports have a calling convention of their own.
- On arm64 the [__std_min, __std_max, __std_minmax and their _element forms](../../../core/libs/prx/libSceLibcInternal/VectorAlgorithms.cpp) (libSceLibcInternal) reproduce SSE's `minps`, `maxps`, `cmpltps`, `cmpeqps` and `ucomiss` one lane at a time on the values' bits: results, the invalid and denormal-operand flags and denormals-are-zero match the x86-64 build record for record, but each lane costs a few integer operations where x86-64 spends one vector instruction for four. Closes when: the lanes use NEON with the flag rules kept.
- On arm64 two [libSceLibcInternal tests](../../../core/libs/prx/libSceLibcInternal/CMakeLists.txt) (libSceLibcInternal) have no native answer. `guest_libc_internal_exception_virtuals` catches in host code, by type, a `std::future_error` libc throws, whose type name differs from macOS libc++'s, as on macOS x86-64. `guest_libc_internal_longjmp` uses x86 assembly and is not built. Closes when: both run as translated guest code in CI.
