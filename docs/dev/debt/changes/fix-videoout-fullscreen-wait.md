# libkernel

## change On macOS the guest runs on a second thread

- On macOS the guest runs on a second thread and the main thread serves the main dispatch queue and the guest's calls from its run loop: AppKit (SDL's Cocoa windows, Metal surfaces, event pumping and game controllers) only works on the main thread, and a guest never hands its thread back. The macOS entry stub of the relinker starts the guest through `Aps5StartGuest` ([MainThreadMacOs.cpp](../../../core/libs/prx/libkernel/Pthread/src/MainThreadMacOs.cpp)), on a thread with the stack size of the main thread (at least 8 MiB), and the guest ends the process with `exit`; a guest entry that returns aborts. libSceVideoOut sends its SDL calls to the main thread with `Aps5RunOnMainThread` (`OnMainThread` in [MainThread.hpp](../../../core/libs/prx/libSceVideoOut/include/MainThread.hpp)), which waits for them and rethrows their exceptions. The calls run one after the other from the run loop and not from the main dispatch queue, because the queue runs nothing else while one of its blocks waits in a nested run loop, and SDL waits that way for a fullscreen switch; a host program that never called `Aps5StartGuest` runs them in place

# libSceVideoOut

## change [Fullscreen transitions]

- [Fullscreen transitions](../../../core/libs/prx/libSceVideoOut/src/HostFullscreen.cpp) (libSceVideoOut) - a switch to or from fullscreen is asked of macOS and followed through the window's notifications, and frames go on meanwhile. macOS refuses a switch while another fullscreen space is closing; it is asked for again every 0.5 seconds, six times in all. After 10 seconds without an answer the switch is given up, the window's real state is taken over and a new switch can be asked for. Never answering and answering two seconds late were only simulated: the test replaces the window's `toggleFullScreen:`. SDL's own fullscreen flag stays unset. Closes when: a switch that macOS itself never answers was seen to end this way.
