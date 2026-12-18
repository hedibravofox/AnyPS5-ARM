# libfontconfig

## add Functional

- [Negative NaN in formatted doubles](../../../core/libs/prx/libfontconfig/src/PatternFormat.cpp) (libfontconfig) - `FcPatternFormat` prints double and matrix values with the host C library's `%g`, as [Fontconfig 2.15.0 fcname.c](https://github.com/fontconfig/fontconfig/blob/72b9a48f57de6204d99ce1c217b5609ee92ece9b/src/fcname.c) does, so a NaN with the sign bit set prints as the host C library prints it: `-nan` with glibc 2.39, measured with the library's compile flags in a standalone program, not through the export. What the console prints for a negative NaN is unmeasured.
