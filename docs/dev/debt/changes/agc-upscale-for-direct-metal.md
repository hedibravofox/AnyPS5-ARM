# libSceAgcDriver

## add Functional

- [Frame generation](../../../core/libs/prx/libSceAgcDriver/Execution/src/FrameGeneration.cpp) (libSceAgcDriver) - with `ANYPS5_FRAME_GEN=1` the picture between two frames is estimated from the two window pictures alone, without motion vectors or depth from the game. One motion is chosen per 32x32 pixels, not blended across block edges, and each pixel weighs the moved picture against the unmoved one on its own. Thin objects in front of a background that moves differently are cut at block edges and speckled with single pixels. The game's own frames are not affected.
