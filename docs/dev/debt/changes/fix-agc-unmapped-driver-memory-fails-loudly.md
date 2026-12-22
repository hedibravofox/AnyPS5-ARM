# libSceAgcDriver

## change [FS table calls on macOS]

- [FS table calls on macOS](../../../core/libs/prx/libSceAgcDriver/Execution/include/Driver/DriverMemory.hpp) (libSceAgcDriver) - a shader that takes the FS table address from user data instead of two `s_mov_b32` literals is not moved off 0xfe0040000 and fails to link; #6160 lists titles that build this address. On native arm64 the moved block at 0xee0000000 cannot be mapped (the dyld shared cache reserves 0x2ea000000 to 0xfc0000000, nothing below 0x4100000000 is free) and the literal rewrite (`RetargetTableCallPointer`) only reaches high words up to 64, so every FS table call throws there (`agc_driver_compute_fs_table_calls`). macOS keeps 0xfe0000000, so the driver block moves to 0xee0000000 and the literals are rewritten to it. Closes when: a user-data table address is rewritten too, and the recompiler reaches the table at any address
