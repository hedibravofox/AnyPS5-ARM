# libkernel

## add Functional

- On macOS arm64 [sceKernelGetModuleInfoFromAddr](../../../core/libs/prx/libkernel/Module/src/ModuleInfo.cpp) (libkernel) reports the program for an address in a guest module that is linked into its executable, with the program's name, segments and frame header. `sceKernelGetModuleInfoForUnwind` and `dl_iterate_phdr` report the module. Closes when: it reads the linked module records too.
