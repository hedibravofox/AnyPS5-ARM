# libSceAgcDriver

## add Functional

- [Metal label order](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm) (libSceAgcDriver, macOS) - a label must not reach guest memory before the GPU work it reports. The Metal backend copies a label that follows other work in a command buffer of its own, which waits for a plain `MTLEvent` the buffer before it signals. That held in 180 of 180 probe rounds on an Apple M5 Pro (a plain event inside one buffer failed 30 of 30); Apple documents no such guarantee. At most 128 buffers are parked before commit; beyond that a label waits on a shared event in its own buffer. After a failed command buffer nothing more is committed, but buffers already committed wait for Metal's timeout. Closes when: Apple documents the order, or another primitive guarantees it.
