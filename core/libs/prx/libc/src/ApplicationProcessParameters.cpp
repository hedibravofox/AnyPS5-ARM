#include "prx/libc/include/ApplicationHeap.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <array>

#include "prx/libc/include/specifics/linux/ElfTypes.hpp"
#include <dlfcn.h>

bool ApplicationGuestHeapApi_nid_no_patch(void** api) {
    (void)api;
    return false;
}

const void* ApplicationEmptyProcessParameters_nid_no_patch() {
    alignas(16) static const std::byte empty[0x40] = {};
    return empty;
}

const void* ApplicationProcessParameters_nid_no_patch() {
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
}
