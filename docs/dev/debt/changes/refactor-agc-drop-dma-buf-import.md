# libSceAgcDriver

## remove [Settled dma-buf imports]

## remove [Sparse dma-buf imports]

## remove [ranges with a shared backing]

## remove [dma-buf imports](../../../core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp)

## change [Host import memory types]

- [Host import memory types](../../../core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp) - an imported range is the guest's own memory, which the CPU reads through the same pointer, so a host-pointer import takes a `HOST_VISIBLE | HOST_COHERENT` memory type (a cached one among those when the device offers it) and refuses the import when the device has none, leaving the range copied and naming the step in the log. A context whose memory properties are not known keeps the first type, as the tests' contexts do. The refusal is covered by `agc_driver_graphics_tests` (`hostImportMemoryTypeTests`) and not by a title.

# libkernel

## remove [direct memory](../../../core/libs/prx/libkernel/DirectMemory/DirectMemory.cpp) lives in one sparse memfd
