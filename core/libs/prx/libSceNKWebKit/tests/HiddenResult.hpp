#ifndef CORE_LIBS_PRX_LIBSCENKWEBKIT_TESTS_HIDDENRESULT_HPP
#define CORE_LIBS_PRX_LIBSCENKWEBKIT_TESTS_HIDDENRESULT_HPP

#include <bit>
#include <new>

#include "prx/libc/include/general/VabiMacros.hpp"

template<typename TResult, typename... TArguments, typename TExport>
TResult* CallWithHiddenResult(TExport function, void* storage, TArguments... arguments) {
    struct Hidden {
        Hidden() = delete;
        Hidden(const Hidden&) = delete;
        ~Hidden() {}
        alignas(TResult) unsigned char bytes[sizeof(TResult)];
    };
    ::new (storage) Hidden(std::bit_cast<Hidden (APS5_VABI*)(TArguments...)>(function)(arguments...));
    return static_cast<TResult*>(storage);
}

#endif
