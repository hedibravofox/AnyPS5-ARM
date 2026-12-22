# libSceVideoOut

## add Functional

- [Flip presents on Metal](../../../core/libs/prx/libSceVideoOut/src/VideoOutDriver.cpp) (libSceVideoOut, macOS) - with a Cocoa window on the Metal subset, a flip's present is not counted as presented (`video_out_flip_overlay`, `_padstatus`, `_window`)
- [Flip after GPU work on Metal](../../../core/libs/prx/libSceVideoOut/src/VideoOutDriver.cpp) (libSceVideoOut, macOS) - on the Metal subset a flip completes before the GPU work submitted ahead of it lands (`video_out_flip_aftergpu`, `video_out_flip_eop_aftergpu`)
- [Borderless fullscreen](../../../core/libs/prx/libSceVideoOut/src/HostFullscreen.cpp) (libSceVideoOut, macOS) - under Cocoa the borderless fullscreen window does not cover its display (`video_out_host_fullscreen_window`)
- [Window thread](../../../core/libs/prx/libSceVideoOut/src/DisplayWindow.cpp) (libSceVideoOut, macOS) - the VideoOut window is made on the thread that opens the port, and AppKit refuses an NSWindow off the main thread, so a port opened from another thread gets no window (`video_out_frame_dump_*` and the guest VideoOut tests that open a port)
