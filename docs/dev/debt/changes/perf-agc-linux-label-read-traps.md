# libSceAgcDriver

## change [Label read traps]

- [Label read traps](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Texture.cpp) (libSceAgcDriver): at a label, a pending linear or small storage image sharing no page with an image a label stores or is storing, not direct memory mapped twice, gets a [read trap](../../../core/libs/prx/libc/src/GuestWriteWatch.cpp), not a store; so does a drawn resident linear target with a host import at a label or interrupt-only `RELEASE_MEM`. A first access stores it all; storing another image over it, eviction or write-back stores it first. Other stores release it once their copy is recorded (earlier reads see old bytes); a CPU store releases those on its pages till the next label. A `GpuMutex` holder touching a trapped page opens it unstored to all till it gives up the mutex, and the draw committer reads unstored what queued items read; a system call reading one unhooked fails; other double mappings go undetected.
