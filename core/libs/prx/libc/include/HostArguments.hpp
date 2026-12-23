#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_HOSTARGUMENTS_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_HOSTARGUMENTS_HPP

#include <cstdarg>

#include "SceTypes.hpp"

#if defined(__aarch64__)

#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <stdexcept>
#include <type_traits>

namespace LibcDetail {

inline constexpr std::uint32_t HostArgumentMark = 0xffffffffu;
inline constexpr std::size_t HostArgumentSlot = 8;

inline VaList HostArgumentList(std::va_list host) {
    VaList list{};
    list.gp_offset = HostArgumentMark;
    list.fp_offset = HostArgumentMark;
    list.overflow_arg_area = host;
    list.reg_save_area = nullptr;
    return list;
}

inline VaList ArgumentList(std::va_list host, void* saveArea) {
    using GuestList = int (*)(const void*, VaList*, void*);
    static const auto guestList = reinterpret_cast<GuestList>(dlsym(RTLD_DEFAULT, "aps5_guest_va_list"));
    VaList list{};
    if (guestList != nullptr && guestList(host, &list, saveArea) == 0) return list;
    return HostArgumentList(host);
}

inline bool IsHostArgumentList(const VaList& list) {
    return list.gp_offset == HostArgumentMark && list.fp_offset == HostArgumentMark;
}

template<class T>
T NextHostArgument(VaList* list) {
    static_assert(sizeof(T) <= HostArgumentSlot);
    T value;
    std::memcpy(&value, list->overflow_arg_area, sizeof(value));
    list->overflow_arg_area = static_cast<char*>(list->overflow_arg_area) + HostArgumentSlot;
    return value;
}

template<class T>
T NextArgument(VaList* list) {
    static_assert(sizeof(T) <= HostArgumentSlot && (std::is_integral_v<T> || std::is_pointer_v<T> || std::is_enum_v<T> || std::is_same_v<T, double>));
    const void* address;
    if constexpr (std::is_same_v<T, double>) {
        if (list->fp_offset < 176) {
            address = static_cast<const char*>(list->reg_save_area) + list->fp_offset;
            list->fp_offset += 16;
            T value;
            std::memcpy(&value, address, sizeof(value));
            return value;
        }
    } else if (list->gp_offset < 48) {
        address = static_cast<const char*>(list->reg_save_area) + list->gp_offset;
        list->gp_offset += 8;
        T value;
        std::memcpy(&value, address, sizeof(value));
        return value;
    }
    return NextHostArgument<T>(list);
}

template<class T>
T NextArgumentOf(void* state) {
    return NextArgument<T>(static_cast<VaList*>(state));
}

[[noreturn]] inline std::va_list HostFormattingUnavailable() {
    throw std::logic_error("libc formats and scans through its own code on arm64");
}

}

#define APS5_VA_BEGIN(last)                                 \
    alignas(16) unsigned char hostArgumentsSave[176];       \
    std::va_list hostArguments;                             \
    va_start(hostArguments, last);                          \
    VaList args[1] = {LibcDetail::ArgumentList(hostArguments, hostArgumentsSave)}
#define APS5_VA_END() va_end(hostArguments)
#define APS5_VA_ARG(type) LibcDetail::NextArgument<type>(args)
#define APS5_VA_GUEST() args
#define APS5_VA_STATE() static_cast<void*>(args)
#define APS5_VA_ADOPT(name, host) VaList name[1] = {LibcDetail::HostArgumentList(host)}
#define APS5_VA_HOST() LibcDetail::HostFormattingUnavailable()
#define APS5_VA_LIST VaList*

#else

namespace LibcDetail {

template<class T>
T NextArgumentOf(void* state) {
    return va_arg(*static_cast<std::va_list*>(state), T);
}

}

#define APS5_VA_BEGIN(last) std::va_list args; va_start(args, last)
#define APS5_VA_END() va_end(args)
#define APS5_VA_ARG(type) va_arg(args, type)
#define APS5_VA_GUEST() reinterpret_cast<VaList*>(args)
#define APS5_VA_STATE() static_cast<void*>(&args)
#define APS5_VA_ADOPT(name, host) VaList* name = reinterpret_cast<VaList*>(host)
#define APS5_VA_HOST() args
#define APS5_VA_LIST std::va_list

#endif

namespace LibcDetail {

class GuestArgumentList {
public:
#if defined(__aarch64__)
    explicit GuestArgumentList(std::va_list host) : list(HostArgumentList(host)) {}
    operator VaList*() { return &list; }

private:
    VaList list;
#else
    explicit GuestArgumentList(std::va_list host) : list(reinterpret_cast<VaList*>(host)) {}
    operator VaList*() const { return list; }

private:
    VaList* list;
#endif
};

}

#endif
