# libSceVideoOut

## add Functional

- [PadInput](../../../core/libs/prx/libSceVideoOut/src/PadInput.cpp) (libSceVideoOut) - on macOS the DualSense trigger state report is not read and a Bluetooth DualSense plays no haptics reports: both need a second HID handle on the controller, and SDL2's macOS hidapi marks only one handle of a device as disconnected (`hid_device_removal_callback` stops at the first match), so SDL's own handle then traps in `hid_close` when the controller leaves
