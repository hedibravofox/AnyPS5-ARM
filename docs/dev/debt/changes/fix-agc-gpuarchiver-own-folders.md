# libSceAgcDriver

## add Functional

- [Apple archiver folders](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalPipelineArchive.mm) (libSceAgcDriver) - Metal makes a `gpuarchiver-*` folder in the user's cache when pipeline functions are added to a binary archive. Its name does not say which process made it, and its lock file is never locked. AnyPS5 processes take a file lock around each archive step and record the folders that appear in a journal named by process ID and start time. Each process removes its own folders, and the first archive step of a process removes those of journals whose process has exited. An archive step takes a new folder as its own only when exactly one appeared, which is what one archive makes. When more appear, another program made some, and none is removed. A Metal program outside AnyPS5 that is not an app bundle shares the folder. If it makes one while an AnyPS5 step made none, that folder is taken as AnyPS5's and removed.
