#ifndef CORE_LIBS_TESTS_PROCESSPARAMETERSFIXTURE_HPP
#define CORE_LIBS_TESTS_PROCESSPARAMETERSFIXTURE_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>
#include "prx/libc/include/specifics/linux/ElfTypes.hpp"
#include <array>

namespace ProcessParametersFixture {
namespace {

[[gnu::section("__APS5DATA,__meta"), gnu::used]] alignas(8) std::array<std::byte, 0x60 + 2 * sizeof(Elf64_Phdr)> metadata{};

bool Install(std::byte* process, std::size_t size) {
    const std::uint64_t version = 2;
    const std::uint64_t loadBias = 0;
    const std::uint64_t count = 2;
    std::memcpy(metadata.data(), &version, sizeof(version));
    std::memcpy(metadata.data() + 0x08, &loadBias, sizeof(loadBias));
    std::memcpy(metadata.data() + 0x58, &count, sizeof(count));
    Elf64_Phdr headers[2]{};
    headers[0].p_type = PT_LOAD;
    headers[1].p_type = 0x61000001;
    for (auto& header : headers) {
        header.p_vaddr = reinterpret_cast<std::uintptr_t>(process);
        header.p_paddr = header.p_vaddr;
        header.p_filesz = size;
        header.p_memsz = size;
    }
    std::memcpy(metadata.data() + 0x60, headers, sizeof(headers));
    return true;
}

}
}

#endif
