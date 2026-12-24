#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_NATIVEFUNCTIONS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_NATIVEFUNCTIONS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalImages.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DeferredDestruction.hpp"
#include <string_view>

namespace AgcDriver::Graphics {

template<typename TFunction>
TFunction NativeFunction(const Context& context, const char* name) {
    static_cast<void>(context);
    const std::string_view function(name);
    if (function == "vkFreeMemory") return reinterpret_cast<TFunction>(DeferringNativeFreeMemory());
    if (function == "vkQueueSubmit") return reinterpret_cast<TFunction>(TrackedNativeQueueSubmit());
    return reinterpret_cast<TFunction>(Metal::NativeDeviceFunction(name));
}

template<typename TFunction>
TFunction NativeResolved(const Context& context, TFunction DeviceFunctions::*member, const char* name) {
    static_cast<void>(member);
    return NativeFunction<TFunction>(context, name);
}

}

#endif
