#include "prx/libkernel/include/Api.hpp"
#include "ProcessParametersFixture.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {
alignas(16) std::array<std::byte, 0x40> process{};
}

static void Require(bool value) { if (!value) std::abort(); }

int main() {
    const std::uint64_t processSize = process.size();
    const std::uint32_t processMagic = 0x4942524f;
    std::memcpy(process.data(), &processSize, sizeof(processSize));
    std::memcpy(process.data() + 8, &processMagic, sizeof(processMagic));
    Require(ProcessParametersFixture::Install(process.data(), process.size()));
    Require(sceCoredumpRegisterCoredumpHandler(0x1000, 0x4000, 7) == 0);
    Require(sceCoredumpUnregisterCoredumpHandler() == 0);
}
