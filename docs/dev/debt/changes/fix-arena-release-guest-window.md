# libkernel

## add Functional

- [Flexible budget of a native title](../../../core/libs/prx/libkernel/Module/src/ModuleInfo.cpp) (libkernel) - `GuestSegmentBytes` counts every data segment of a native arm64 executable, which holds the title's own segments, those of its modules and the translator's tables. The available flexible memory is therefore a little low: 4.6 MiB for Hollow Knight (115.9 MiB counted, 111.3 MiB in its files) and 2.7 MiB for GTA V (104.7 and 102.0). Closes when: a native executable counts the program headers `dl_iterate_phdr` lists for the program and its linked modules.
