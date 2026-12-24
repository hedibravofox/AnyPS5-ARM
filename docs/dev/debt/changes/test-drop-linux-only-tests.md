# libkernel

## change is `off` when unset and `auto` is not the default

- [APS5_GAME_MODE](../../../core/libs/prx/libkernel/System/src/HostPerformanceProcess.cpp) (libkernel) is `off` when unset and `auto` is not the default, because nothing was measured to say what the activity changes for a title (priority, frame pacing, power draw), and a default that changes scheduling for everyone must be measured first. Whether `on` helps or hurts a title is unmeasured.

## remove the request ends from the libc shutdown callbacks

## remove the library names (`libgamemode.so.0`, then `libgamemode.so`)

## remove [Named shared memory mapped executable on Linux]
