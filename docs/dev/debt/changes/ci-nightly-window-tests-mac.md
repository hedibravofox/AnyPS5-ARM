# libSceVideoOut

## add Functional

- [Borderless fullscreen](../../../core/libs/prx/libSceVideoOut/src/HostFullscreen.cpp) (libSceVideoOut, macOS) - under Cocoa `video_out_host_fullscreen_window` fails. In an x86-64 run the borderless window did not cover its display; in a native arm64 run `SDL_SetWindowFullscreen` already failed, with no error text, when the window first entered fullscreen. Whether a covered or locked desktop is the cause is not known. Closes when: the test passes with an unlocked desktop
