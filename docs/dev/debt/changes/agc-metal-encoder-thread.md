# libSceAgcDriver

## add Functional

- [Metal encoder thread](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm) (libSceAgcDriver, macOS) - `vkQueueSubmit` hands each submission to one thread of the backend, which encodes it into Metal command buffers in submission order; `APS5_METAL_ENCODE_INLINE` encodes on the caller instead. A failure while encoding (an unsupported command, a lost device) is therefore thrown from the next submit, fence or semaphore call, wait-idle or present, not from the submit that recorded it. Fences, semaphores, pipelines and query pools are freed on that thread after the submissions queued before the free. No test submits from two threads at once, because the driver serialises its submits under its GPU mutex. After a failure, command buffers already committed still wait for Metal's own timeout.
