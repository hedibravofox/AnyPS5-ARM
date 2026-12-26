# libSceAgcDriver

## add Functional

- [Split submissions](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm) - when the part of a split submission that signals another queue fails on the GPU, it is not known whether Metal still sends that signal. If it does not, a wait for the idle queue lasts until Metal ends the command buffer that waits for the signal; the wait prints a line every five seconds
