# libkernel

## add Functional

- [dlopen](../../../core/libs/prx/libkernel/Module/src/DynamicLoader.cpp) (libkernel) on native arm64 opens a guest module that the translator linked into the program. Such a module is never unloaded: `dlclose` and `sceKernelStopUnloadModule` only close the handle, and a later load does not start it again. A lookup on its handle searches the whole program, so when two linked modules export the same name, both handles find the same one.
