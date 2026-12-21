# libwebrtc

## add Functional

- [rtc::webrtc_checks_impl::FatalLog and rtc::webrtc_logging_impl::Log on arm64](../../../core/libs/prx/libwebrtc/src/LogMessage.cpp) (libwebrtc) - both exports read their variadic arguments with the host's va_arg, which takes log metadata structures and long doubles by value. In a translated arm64 game the guest passes those arguments in System V registers and stack, which libc's argument lists (`APS5_VA_BEGIN`, used by the other variadic exports) read only for integers, pointers and doubles. On arm64 these two exports therefore read the wrong arguments when guest code calls them. Closes when: libc's argument lists read System V structures and long doubles and the two exports use them.
