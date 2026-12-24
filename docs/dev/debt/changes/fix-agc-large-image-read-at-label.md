# libSceAgcDriver

## change [Tiled images read after a label]

- [Tiled images read after a label](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Texture.cpp) (libSceAgcDriver): at a label or an interrupt without a label, a tiled image over 64 KiB is made readable for the CPU only on its first write, or on a write more than 8 flips after the one before. Up to 1 MiB it is stored then; a larger one gets a read trap and is stored when the CPU touches it, or stored at once when the trap cannot be set. An image written more often stays on the GPU until something else stores it, so a CPU read after its label sees old bytes. Writes are compared by flip serial, so writes within a flip count as one. The 1 MiB and 8 flip limits are a heuristic from PPSA06866, not measured console behaviour. What the read trap costs in a title has not been measured: compare the speed with and without it (`APS5_NO_LABEL_READ_TRAP=1` stores at the label instead).

## add Functional

- [Flips without a label](../../../core/libs/prx/libSceAgcDriver/Execution/src/Driver/Packets/PacketExecution.cpp) (libSceAgcDriver): a flip stores only linear images that were drawn into. Every other image written on the GPU can still have old bytes in memory when the title sees the flip. Whether titles use a flip as the sign that such an image can be read is not known.
- [`APS5_EAGER_WRITEBACK`](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Texture.cpp) (libSceAgcDriver): a store made at once by this switch is not ordered before the label that follows it, so a CPU read right after the label can still see the old bytes.
