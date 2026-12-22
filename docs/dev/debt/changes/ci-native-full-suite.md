# libSceAgcDriver

## add Functional

- [Native arm64 test failures](../../../core/libs/prx/libSceAgcDriver/tests): 32 AGC tests fail in the native arm64 build and pass in the x86-64 build under Rosetta on the same Mac (full run of 2026-12-22); one of them, `agc_driver_compute_fs_table_calls`, ends with a bus error. They cover image tables, native depth publication, MSAA DCC and CMASK clears, pipelined flush read order, linked code dependencies, shader table snapshots and write tracking. The causes are not known. CI leaves them out of the native job through the `arm64` lines of the [known-failures file](../../../.github/anytogether-ci/ctest-known-failures.txt); each line goes when its test passes.
