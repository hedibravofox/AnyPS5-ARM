#include "prx/libkernel/System/include/HostCpu.hpp"
#include "prx/libc/include/general/LogMacros.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

enum class Register : std::uint8_t {
    Leaf1Ecx,
    Leaf1Edx,
    Leaf7Ebx,
    Leaf7Ecx,
    LeafDSub1Eax,
    Leaf80000001Ecx,
    Leaf80000008Ebx
};

struct FeatureBit {
    const char* Name;
    Register Source;
    unsigned Bit;
    bool Required;
};

constexpr FeatureBit kFeatures[] = {
    {"SSE", Register::Leaf1Edx, 25, true},
    {"SSE2", Register::Leaf1Edx, 26, true},
    {"SSE3", Register::Leaf1Ecx, 0, true},
    {"SSSE3", Register::Leaf1Ecx, 9, true},
    {"SSE4.1", Register::Leaf1Ecx, 19, true},
    {"SSE4.2", Register::Leaf1Ecx, 20, true},
    {"POPCNT", Register::Leaf1Ecx, 23, true},
    {"LZCNT", Register::Leaf80000001Ecx, 5, true},
    {"BMI1", Register::Leaf7Ebx, 3, true},
    {"BMI2", Register::Leaf7Ebx, 8, true},
    {"MOVBE", Register::Leaf1Ecx, 22, true},
    {"CMPXCHG16B", Register::Leaf1Ecx, 13, true},
    {"LAHF/SAHF", Register::Leaf80000001Ecx, 0, true},
    {"AVX", Register::Leaf1Ecx, 28, true},
    {"AVX2", Register::Leaf7Ebx, 5, true},
    {"FMA", Register::Leaf1Ecx, 12, true},
    {"F16C", Register::Leaf1Ecx, 29, true},
    {"AES", Register::Leaf1Ecx, 25, false},
    {"PCLMULQDQ", Register::Leaf1Ecx, 1, false},
    {"RDRAND", Register::Leaf1Ecx, 30, false},
    {"RDSEED", Register::Leaf7Ebx, 18, false},
    {"ADX", Register::Leaf7Ebx, 19, false},
    {"SHA", Register::Leaf7Ebx, 29, false},
    {"CLFLUSHOPT", Register::Leaf7Ebx, 23, false},
    {"CLWB", Register::Leaf7Ebx, 24, false},
    {"RDPID", Register::Leaf7Ecx, 22, false},
    {"XSAVEOPT", Register::LeafDSub1Eax, 0, false},
    {"XSAVEC", Register::LeafDSub1Eax, 1, false},
    {"SSE4A", Register::Leaf80000001Ecx, 6, false},
    {"PREFETCHW", Register::Leaf80000001Ecx, 8, false},
    {"CLZERO", Register::Leaf80000008Ebx, 0, false},
};

constexpr unsigned kOsxsaveBit = 27;
constexpr std::uint64_t kXcr0SseAvxState = 0x6;

std::uint32_t Value(const HostCpuRegisters& registers, const Register source) {
    switch (source) {
    case Register::Leaf1Ecx:
        return registers.Leaf1Ecx;
    case Register::Leaf1Edx:
        return registers.Leaf1Edx;
    case Register::Leaf7Ebx:
        return registers.Leaf7Ebx;
    case Register::Leaf7Ecx:
        return registers.Leaf7Ecx;
    case Register::LeafDSub1Eax:
        return registers.LeafDSub1Eax;
    case Register::Leaf80000001Ecx:
        return registers.Leaf80000001Ecx;
    case Register::Leaf80000008Ebx:
        return registers.Leaf80000008Ebx;
    }
    throw std::logic_error("unknown CPUID register");
}

bool AvxStateEnabled(const HostCpuRegisters& registers) {
    return (registers.Leaf1Ecx >> kOsxsaveBit & 1) != 0 && (registers.Xcr0 & kXcr0SseAvxState) == kXcr0SseAvxState;
}

std::string DisplayModel(const std::string& model) {
    const auto end = model.find_last_not_of(' ');
    return end == std::string::npos ? std::string("unknown model") : model.substr(0, end + 1);
}

std::string Join(const std::vector<std::string>& names) {
    std::string text;
    for (const auto& name : names) {
        if (!text.empty()) text += ", ";
        text += name;
    }
    return text;
}

}

HostCpuRegisters ReadHostCpuRegisters() {
    HostCpuRegisters registers;
    return registers;
}

std::string HostCpuModel() {
    return {};
}

std::vector<HostCpuFeature> HostCpuFeatures(const HostCpuRegisters& registers) {
    std::vector<HostCpuFeature> features;
    features.reserve(std::size(kFeatures) + 1);
    for (const auto& feature : kFeatures)
        features.push_back({feature.Name, feature.Required, (Value(registers, feature.Source) >> feature.Bit & 1) != 0});
    features.push_back({"OS AVX state (XCR0)", true, AvxStateEnabled(registers)});
    return features;
}

std::vector<std::string> MissingHostCpuFeatures(const HostCpuRegisters& registers) {
    std::vector<std::string> missing;
    for (const auto& feature : HostCpuFeatures(registers))
        if (feature.Required && !feature.Present) missing.emplace_back(feature.Name);
    return missing;
}

namespace {

HostCpuText PackText(const std::string& text) {
    HostCpuText packed{};
    std::memcpy(packed.value, text.data(), std::min(text.size(), sizeof(packed.value) - 1));
    return packed;
}

}

extern "C" {

HostCpuRegisters ReadHostCpuRegisters_nid_no_patch() {
    return ReadHostCpuRegisters();
}

HostCpuText HostCpuModel_nid_no_patch() {
    return PackText(HostCpuModel());
}

HostCpuText MissingHostCpuFeatures_nid_no_patch(const HostCpuRegisters* registers) {
    return PackText(Join(MissingHostCpuFeatures(*registers)));
}

}

void CheckHostCpu(const HostCpuRegisters& registers, const std::string& model) {
    const auto missing = MissingHostCpuFeatures(registers);
    if (missing.empty()) return;
    throw std::runtime_error("The host CPU (" + DisplayModel(model) + ") lacks " + Join(missing) +
        ". The PS5's Zen 2 CPU has these extensions and titles run their instructions natively, so this CPU cannot run them.");
}

