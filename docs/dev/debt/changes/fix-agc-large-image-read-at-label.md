# libSceAgcDriver

## add Functional

- [Tiled images written on consecutive flips](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Texture.cpp) (libSceAgcDriver): at a label, a pending tiled storage image over 64 KiB is stored, or over 1 MiB gets a read trap, only on its first write or after more than 8 flips without one. One written more often stays on the GPU until something else stores it, so a CPU read after its label sees the old bytes. A read trap over 1 MiB falls back to a store of the whole image when the trap cannot be set.
- [`APS5_EAGER_WRITEBACK`](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Texture.cpp) (libSceAgcDriver): a store made at once by this switch is not ordered before the label that follows it, so a CPU read right after the label can still see the old bytes, as `ReadLargeAfterLabel` in `LinearReadbackLabel.cpp` does without the read trap or the store at the label.
