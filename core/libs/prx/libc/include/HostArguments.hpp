#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_HOSTARGUMENTS_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_HOSTARGUMENTS_HPP

#include <cstdarg>

#include "SceTypes.hpp"

#if defined(__aarch64__)

#include <cstdint>
#include <cstring>
#include <stdexcept>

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

[[noreturn]] inline std::va_list HostFormattingUnavailable() {
    throw std::logic_error("libc formats and scans through its own code on arm64");
}

}

#define APS5_VA_BEGIN(last) std::va_list hostArguments; va_start(hostArguments, last); VaList args[1] = {LibcDetail::HostArgumentList(hostArguments)}
#define APS5_VA_END() va_end(hostArguments)
#define APS5_VA_ARG(type) LibcDetail::NextHostArgument<type>(args)
#define APS5_VA_HOST() LibcDetail::HostFormattingUnavailable()
#define APS5_VA_LIST VaList*

#else

#define APS5_VA_BEGIN(last) std::va_list args; va_start(args, last)
#define APS5_VA_END() va_end(args)
#define APS5_VA_ARG(type) va_arg(args, type)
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
