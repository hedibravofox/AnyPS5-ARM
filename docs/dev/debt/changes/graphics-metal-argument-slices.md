# libSceAgcDriver

## add Process exit

- [Abort at exit after a frame replay on Metal](../../../core/libs/prx/libSceAgcDriver/Graphics/src/BufferPool.cpp) (libSceAgcDriver) - about one office replay in 40 (`agc_frame_replay --repeat 1 --flips 1` with `--dump` regions, Metal, macOS 27.3, Apple M5 Pro) aborts after writing its output, with `mutex lock failed: Invalid argument` (exit 134), with argument slices on or off (`APS5_METAL_ARGUMENT_SLICES=0`) and with the exit-time profile output fix. A crash report (cold office replay, 21 December 2026) shows the cause: the write-watch resolver (`GuestWriteWatch` `Watch::resolve`) still runs at exit, resolves a label trap through `GuestMemory::FlushGpuWrites` and `StorageTexture::AccessKeptByCpu`, and drops the last `StorageTexture`, whose `BufferPool` destructor calls `BufferPool::PutSlot` on a mutex exit already destroyed. The resolver thread is not stopped before static destruction.
