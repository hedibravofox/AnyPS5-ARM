# libc

## add Functional

- On arm64 every printf-family export formats through libc's own formatter ([WindowsFormatting](../../../core/libs/prx/libc/include/WindowsFormatting.hpp)) and every stream scan through its own scanner; the host's `vsnprintf`, `vfprintf` and `vfscanf` never receive an argument list there. On x86-64 a format without a float, `%n`, `%p`, a wide or numbered argument or a precision on `%s` still goes to the host, so a difference between the two for such a format would show only on arm64; libc's formatting tests do not run on arm64 until libc links there. Closes when: those tests pass on arm64.
- On arm64 a `...` export reads its own arguments as 8-byte stack slots ([HostArguments](../../../core/libs/prx/libc/include/HostArguments.hpp)), which is Apple's arm64 rule for variadic arguments; `host_arguments` pins it for the types a format can name. A `long double` argument of such a call is read as the 8-byte double the caller passed. Arguments of a translated guest caller, which are not in that layout, are not handled by this path. Closes when: the translator's calls into the `...` exports build the console's argument list.
