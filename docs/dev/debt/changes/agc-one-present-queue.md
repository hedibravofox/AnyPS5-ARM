# libSceAgcDriver

## change [Presentation under the GPU mutex]

- [Presentation under the GPU mutex](../../../core/libs/prx/libSceAgcDriver/Execution/src/VulkanDevice.cpp) (libSceAgcDriver) - the driver has one queue, and `QueuePresent` runs under `GuestMemory::GpuMutex`, so the draw committer and the queue workers wait for as long as the present blocks. That includes the wait for the window's next drawable. How long it is was not measured with the Metal backend. Closes when: a trace shows no `GpuMutex.wait.*` behind `Vulkan.QueuePresent`, or the wait for the drawable happens outside the mutex.
