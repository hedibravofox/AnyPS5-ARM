#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_HOSTTHREADSLOT_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_HOSTTHREADSLOT_HPP

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <type_traits>


template<typename TValue, typename TTag>
class HostThreadSlot {
    static_assert(std::is_trivially_copyable_v<TValue> && sizeof(TValue) <= sizeof(std::uintptr_t));

public:
    static TValue Get() noexcept {
        const auto bits = load();
        TValue value;
        std::memcpy(&value, &bits, sizeof(TValue));
        return value;
    }

    static void Set(TValue value) noexcept {
        std::uintptr_t bits = 0;
        std::memcpy(&bits, &value, sizeof(TValue));
        store(bits);
    }

private:
    static std::uintptr_t& bitsOfThread() noexcept {
        static thread_local std::uintptr_t bits = 0;
        return bits;
    }

    static std::uintptr_t load() noexcept { return bitsOfThread(); }
    static void store(std::uintptr_t bits) noexcept { bitsOfThread() = bits; }
};

#endif
