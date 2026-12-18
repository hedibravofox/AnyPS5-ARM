#include "prx/libc/include/ApplicationHeap.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <array>

#if defined(__linux__) || defined(__APPLE__) || defined(__EMSCRIPTEN__)
#include "prx/libc/include/specifics/linux/ElfTypes.hpp"
#include <dlfcn.h>
#endif

bool ApplicationGuestHeapApi_nid_no_patch(void** api) {
#ifdef __linux__
    static const auto guest = [] {
        constexpr std::array<const char*, 10> names{
            "gQX+4GDQjpM#guest", "tIhsqj0qsFE#guest", "2X5agFjKxMc#guest", "Y7aJ1uydPMo#guest",
            "Ujf3KzMvRmI#guest", "OGybVuPAhAY#guest", "cVSk9y8URbc#guest", "CC-BLMBu9-I#guest",
            "KuOuD58hqn4#guest", "NDcSfcYZRC8#guest"
        };
        std::array<void*, 10> result{};
        bool found = false;
        for (std::size_t index = 0; index < names.size(); ++index) {
            result[index] = ::dlsym(RTLD_DEFAULT, names[index]);
            found |= result[index] != nullptr;
        }
        if (!found) return result;
        if (result[0] == nullptr) throw std::runtime_error("application heap: incomplete guest allocator API");
        Dl_info owner{};
        if (!::dladdr(result[0], &owner) || owner.dli_fbase == nullptr || owner.dli_fname == nullptr)
            throw std::runtime_error("application heap: cannot identify guest allocator owner");
        for (std::size_t index = 1; index < names.size(); ++index) {
            Dl_info info{};
            if (result[index] == nullptr || !::dladdr(result[index], &info) || info.dli_fbase != owner.dli_fbase)
                throw std::runtime_error("application heap: incomplete or mixed guest allocator API");
        }
        if (::dlopen(owner.dli_fname, RTLD_LAZY | RTLD_NOLOAD) == nullptr)
            throw std::runtime_error("application heap: cannot retain guest allocator owner");
        return result;
    }();
    if (guest[0] == nullptr) return false;
    std::memcpy(api, guest.data(), sizeof(guest));
    return true;
#else
    (void)api;
    return false;
#endif
}

const void* ApplicationEmptyProcessParameters_nid_no_patch() {
    alignas(16) static const std::byte empty[0x40] = {};
    return empty;
}

const void* ApplicationProcessParameters_nid_no_patch() {
#if defined(__linux__) || defined(__APPLE__) || defined(__EMSCRIPTEN__)
    struct Search {
        const void* parameters = nullptr;
        bool invalid = false;
    } search;
    dl_iterate_phdr([](dl_phdr_info* image, std::size_t, void* data) {
        auto& result = *static_cast<Search*>(data);
        if (image->dlpi_name != nullptr && image->dlpi_name[0] != '\0') return 0;
        for (std::uint16_t index = 0; index < image->dlpi_phnum; ++index) {
            const auto& header = image->dlpi_phdr[index];
            if (header.p_type != 0x61000001) continue;
            if (result.parameters != nullptr || header.p_filesz < 0x40) {
                result.invalid = true;
                return 1;
            }
            bool mapped = false;
            for (std::uint16_t loadIndex = 0; loadIndex < image->dlpi_phnum; ++loadIndex) {
                const auto& load = image->dlpi_phdr[loadIndex];
                if (load.p_type == PT_LOAD && header.p_vaddr >= load.p_vaddr && header.p_vaddr - load.p_vaddr <= load.p_memsz && header.p_filesz <= load.p_memsz - (header.p_vaddr - load.p_vaddr)) mapped = true;
            }
            if (!mapped) {
                result.invalid = true;
                return 1;
            }
            result.parameters = reinterpret_cast<const void*>(image->dlpi_addr + header.p_vaddr);
        }
        return 1;
    }, &search);
    if (search.invalid || search.parameters == nullptr) throw std::runtime_error("application heap: invalid or missing process parameters");
    return search.parameters;
#else
    throw std::runtime_error("application heap: unsupported executable format");
#endif
}
