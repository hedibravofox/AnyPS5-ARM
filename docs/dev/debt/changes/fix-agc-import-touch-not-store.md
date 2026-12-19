# libSceAgcDriver

## add Functional

- [CPU stores of unchanged bytes during an import](../../../core/libs/prx/libSceAgcDriver/Execution/src/GuestMemory.cpp) (libSceAgcDriver): if the CPU stores exactly the bytes already in memory during an import, while a newer GPU result is pending there, the GPU result overwrites that store. A macOS import opens its pages for writing, so a CPU store made during it is known only by its changed bytes, and a storage image's write-back keeps GPU results over pages that an import only touched. Frame captures still list every page that may have been touched. No title is known to hit it.
