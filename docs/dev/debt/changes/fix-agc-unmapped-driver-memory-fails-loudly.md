# libSceAgcDriver

## change [FS table calls on macOS]

- [FS table calls on macOS](../../../core/libs/prx/libSceAgcDriver/Execution/include/Driver/DriverMemory.hpp) (libSceAgcDriver) - a shader that takes the FS table address from user data instead of constant scalar moves is not moved off 0xfe0040000 and fails to link; #6160 lists titles that build this address. macOS keeps 0xfe0000000 for itself and native arm64 keeps 0x2ea000000 to 0xfc0000000 for the dyld shared cache, so the driver block lives at 0x10ee0000000 there, and the driver rewrites a constant table address to it in the guest code (`RetargetTableCallPointer`, high word through `s_movk_i32`). A block that cannot be mapped, or an address the rewrite cannot encode (2^47 or above), makes the dispatch throw. Closes when: a table address from user data is rewritten too
