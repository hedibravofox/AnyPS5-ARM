#include "DeviceFeature.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <iterator>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ShaderRecompiler;

constexpr std::uint32_t DsAddU64 = 0xd9000000u;
constexpr std::uint32_t DsAddU32Hi = 0xd8000004u;
constexpr std::uint32_t DsIncU32Hi = 0xd80c0004u;
constexpr std::uint32_t DsOperands = 0x00000201u;
constexpr std::uint32_t DsOperand32 = 0x00000401u;
constexpr std::uint32_t FlatAtomicAddU32 = 0xdcc90000u;
constexpr std::uint32_t FlatAtomicOperands = 0x0a7d0402u;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

RecompileResult RecompileProgram(std::span<const std::uint32_t> code, bool ldsLockFences) {
    const std::array<std::uint32_t, 7> capabilities{ShaderRecompiler::DeviceFeature::Shader, ShaderRecompiler::DeviceFeature::GroupNonUniform, ShaderRecompiler::DeviceFeature::GroupNonUniformBallot, ShaderRecompiler::DeviceFeature::GroupNonUniformShuffle, ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::PhysicalStorageBufferAddresses, ShaderRecompiler::DeviceFeature::StorageBuffer8BitAccess};
    const std::array<std::uint32_t, 4> userData{};
    const std::array<std::string_view, 2> extensions{"SPV_KHR_physical_storage_buffer", "SPV_KHR_8bit_storage"};
    RecompileRequest request{};
    request.shader = {ShaderStage::Compute, 0x20000u, code, 0, {}};
    request.context.waveSize = 32;
    request.context.userDataBaseRegister = 0;
    request.context.userData = userData;
    request.context.compute = ShaderComputeStageInfo{{64u, 1u, 1u}, 4u, {false, false, false}, false, 1u};
    request.target.vulkanVersion = 0x00403000u;
    request.target.spirvVersion = 0x00010600u;
    request.target.subgroupSize = 32;
    request.target.bdaAbiVersion = 1;
    request.target.supportedCapabilities = capabilities;
    request.target.supportedExtensions = extensions;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024;
    request.target.maxWorkgroupSharedMemoryBytes = 49152;
    request.target.ldsLockFences = ldsLockFences;
    request.layout = {0, 0, 0, 128};
    request.useCache = false;
    auto result = Recompile(request);
    Require(!result.msl.empty(), "the LDS atomic program has no Metal text: " + result.mslRefusal);
    return result;
}

RecompileResult RecompileBody(std::initializer_list<std::uint32_t> body, bool ldsLockFences) {
    std::vector<std::uint32_t> code{0x7e020280u, 0x7e0402c1u, 0x7e060280u, 0x7e080281u};
    code.insert(code.end(), body);
    code.insert(code.end(), {0xbf8cc07fu, 0xbf810000u});
    return RecompileProgram(code, ldsLockFences);
}

constexpr std::string_view MetalLock = "reinterpret_cast<threadgroup atomic_uint*>(&aps5_lds[0x4u])";
constexpr std::string_view MetalFence = "atomic_thread_fence(mem_flags::mem_threadgroup, memory_order_seq_cst, thread_scope_threadgroup);";
constexpr std::string_view MetalTake = "aps5_atomic_lock_take(";

std::vector<std::string> MetalLines(const std::string& text) {
    std::vector<std::string> lines;
    for (std::size_t begin = 0; begin < text.size();) {
        const auto end = std::min(text.find('\n', begin), text.size());
        const auto first = std::min(text.find_first_not_of(' ', begin), end);
        if (first != end) lines.push_back(text.substr(first, end - first));
        begin = end + 1u;
    }
    return lines;
}

bool MetalLocksLds(const std::string& text, std::size_t expected) {
    const auto lines = MetalLines(text);
    const auto init = std::find(lines.begin(), lines.end(), "if (aps5_index == 0u) atomic_store_explicit(" + std::string(MetalLock) + ", 0u, memory_order_relaxed);");
    if (init == lines.end() || std::next(init) == lines.end() || *std::next(init) != "threadgroup_barrier(mem_flags::mem_threadgroup);") return false;
    std::size_t regions = 0;
    for (auto line = lines.begin(); line != lines.end(); ++line) {
        if (line == init) continue;
        const auto take = line->find(MetalTake);
        if (take == std::string::npos) {
            if (line->find("_explicit(") != std::string::npos && line->find("aps5_device_word(") == std::string::npos) return false;
            continue;
        }
        const auto name = line->substr(take + MetalTake.size(), line->find(')', take) - take - MetalTake.size());
        if (*line != "if (simd_is_first() && " + std::string(MetalTake) + name + ")) {") return false;
        if (std::find(lines.begin(), line, "threadgroup atomic_uint* const " + name + " = " + std::string(MetalLock) + ";") == line) return false;
        const auto release = std::find(line, lines.end(), "atomic_exchange_explicit(" + name + ", 0u, memory_order_relaxed);");
        if (release - line < 4 || *std::next(line) != MetalFence || *std::prev(release) != MetalFence) return false;
        const auto accesses = std::count_if(line + 2, release - 1, [](const std::string& access) { return access.find("atomic_") != std::string::npos; });
        const auto fences = std::count_if(line + 2, release - 1, [](const std::string& access) { return access.find("atomic_thread_fence(") != std::string::npos; });
        if (accesses == 0 || fences != 0) return false;
        line = release;
        ++regions;
    }
    return regions == expected;
}

std::string ReplaceOne(std::string text, std::string_view part, std::string_view replacement, bool last) {
    const auto at = last ? text.rfind(part) : text.find(part);
    Require(at != std::string::npos, "the Metal text does not contain " + std::string(part));
    return text.replace(at, part.size(), replacement);
}

void CheckMetalLock(std::initializer_list<std::uint32_t> body, std::size_t regions, const std::string& name) {
    const auto accepts = [=](const std::string& text) { return MetalLocksLds(text, regions); };
    for (const bool ldsLockFences : {false, true}) {
        const auto source = MslSource(RecompileBody(body, ldsLockFences), name);
        const auto text = MslMain(source, name);
        const auto message = name + " does not hold the workgroup lock between two threadgroup fences in the Metal text";
        for (const bool last : {false, true}) {
            RequireMslText(text, ReplaceOne(text, MetalFence, "", last), message, accepts);
            RequireMslText(text, ReplaceOne(text, "atomic_exchange_explicit(", "atomic_load_explicit(", last), message, accepts);
            RequireMslText(text, ReplaceOne(text, "simd_is_first() && ", "", last), message, accepts);
            RequireMslText(text, ReplaceOne(text, MetalTake, "aps5_no_lock(", last), message, accepts);
        }
        RequireMslText(text, ReplaceText(text, "mem_flags::mem_threadgroup, memory_order_seq_cst", "mem_flags::mem_device, memory_order_seq_cst"), message, accepts);
        RequireMslText(text, ReplaceText(text, "if (aps5_index == 0u) ", ""), name + " does not let only invocation zero open the workgroup lock in the Metal text", accepts);
        RequireMslText(source, ReplaceText(source, "(lock, &free, 1u, ", "(lock, &free, 0u, "), name + " does not take the workgroup lock with a compare exchange from 0 to 1 in the Metal text", [](const std::string& whole) {
            const auto begin = whole.find("bool aps5_atomic_lock_take(");
            if (begin == std::string::npos) return false;
            const auto take = whole.substr(begin, whole.find("\n}\n", begin) - begin);
            return take.find("uint free = 0u;") != std::string::npos && take.find("return atomic_compare_exchange_weak_explicit(lock, &free, 1u, ") != std::string::npos;
        });
    }
}

void CheckNoMetalLock(std::initializer_list<std::uint32_t> body, const std::string& locked, const std::string& name) {
    const auto text = MslMain(MslSource(RecompileBody(body, true), name), name);
    RequireMslText(text, locked, name + " alone got a workgroup lock in the Metal text", [](const std::string& main) {
        return main.find(MetalTake) == std::string::npos && main.find(MetalLock) == std::string::npos && CountText(main, "threadgroup uint aps5_lds[4];") == 1u && main.find("reinterpret_cast<threadgroup atomic_uint*>(") != std::string::npos;
    });
}

void CheckMetalLocks() {
    CheckMetalLock({DsAddU64, DsOperands}, 1, "ds_add_u64");
    CheckMetalLock({DsAddU64, DsOperands, DsAddU32Hi, DsOperand32}, 2, "ds_add_u32 with ds_add_u64");
    CheckMetalLock({DsAddU64, DsOperands, DsIncU32Hi, DsOperand32}, 2, "ds_inc_u32 with ds_add_u64");
    CheckMetalLock({DsAddU64, DsOperands, FlatAtomicAddU32, FlatAtomicOperands}, 2, "a 32-bit flat atomic with ds_add_u64");
    const auto locked = MslMain(MslSource(RecompileBody({DsAddU64, DsOperands}, true), "ds_add_u64"), "ds_add_u64");
    CheckNoMetalLock({DsAddU32Hi, DsOperand32}, locked, "ds_add_u32");
    CheckNoMetalLock({DsIncU32Hi, DsOperand32}, locked, "ds_inc_u32");
    CheckNoMetalLock({FlatAtomicAddU32, FlatAtomicOperands}, locked, "a 32-bit flat atomic");
}

}

int main() {
    try {
        CheckMetalLocks();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "SpirvLdsAtomicLock: %s\n", error.what());
        return 1;
    }
    std::puts("SpirvLdsAtomicLock: 32-bit LDS atomics take the 64-bit workgroup lock only in programs with a 64-bit LDS atomic");
    return 0;
}
