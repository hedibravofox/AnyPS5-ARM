#include "DeviceFeature.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace {

constexpr std::array<std::uint32_t, 19> BranchedLdsStep{
    0x34040082u, 0x4a020081u, 0xd8340000u, 0x00000102u, 0xbf8cc07fu, 0xbf8a0000u, 0x7da800ffu, 0x00000080u,
    0xbf880006u, 0xd8d80200u, 0x03000002u, 0xbf8cc07fu, 0x4a020701u, 0xd8340000u, 0x00000102u, 0xbefe03c1u,
    0xbf8cc07fu, 0xbf8a0000u, 0xbf810000u,
};

constexpr std::array<std::uint32_t, 5> LdsHalfStore{0x34040082u, 0xd87c0400u, 0x00000102u, 0xbf8cc07fu, 0xbf810000u};
constexpr std::array<std::uint32_t, 5> LdsByteStore{0x34040082u, 0xd8780400u, 0x00000102u, 0xbf8cc07fu, 0xbf810000u};
constexpr std::array<std::uint32_t, 5> LdsAtomicAdd{0x34040082u, 0xd8000400u, 0x00000102u, 0xbf8cc07fu, 0xbf810000u};
constexpr std::array<std::uint32_t, 5> LdsAtomicMax{0x34040082u, 0xd84c0400u, 0x00000102u, 0xbf8cc07fu, 0xbf810000u};
constexpr std::array<std::uint32_t, 8> BufferAtomicAdd{0x34040082u, 0x7e020281u, 0xe0c85000u, 0x80000102u, 0xbf8c3f70u, 0xe0701000u, 0x80000102u, 0xbf810000u};
constexpr std::array<std::uint32_t, 8> BufferAtomicFMin{0x34040082u, 0x7e020300u, 0xe0fc5000u, 0x80000102u, 0xbf8c3f70u, 0xe0701000u, 0x80000102u, 0xbf810000u};

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

ShaderRecompiler::RecompileResult recompileProgram(std::span<const std::uint32_t> code, std::uint32_t threads, bool deviceScopeLdsMemoryBarriers, bool deviceAtomicWorkgroupMemoryBarriers = false, std::span<const std::uint32_t> userData = {}) {
    using namespace ShaderRecompiler;
    const std::array<std::uint32_t, 3> capabilities{ShaderRecompiler::DeviceFeature::Shader, ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::GroupNonUniform};
    const std::array<std::string_view, 1> extensions{"SPV_KHR_storage_buffer_storage_class"};
    RecompileRequest request{};
    request.shader = {ShaderStage::Compute, 0x20000u, code, 0, {}};
    request.context.waveSize = 32;
    request.context.userData = userData;
    request.context.compute = ShaderComputeStageInfo{{threads, 1u, 1u}, 512u, {false, false, false}, false, 1u};
    request.target.vulkanVersion = 0x00403000u;
    request.target.spirvVersion = 0x00010600u;
    request.target.subgroupSize = 32;
    request.target.bdaAbiVersion = 1;
    request.target.supportedCapabilities = capabilities;
    request.target.supportedExtensions = extensions;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024;
    request.target.maxWorkgroupSharedMemoryBytes = 49152;
    request.target.deviceScopeLdsMemoryBarriers = deviceScopeLdsMemoryBarriers;
    request.target.deviceAtomicWorkgroupMemoryBarriers = deviceAtomicWorkgroupMemoryBarriers;
    request.layout = {0, 0, 0, 128};
    request.useCache = false;
    return Recompile(request);
}

std::string metalText(std::span<const std::uint32_t> code, std::uint32_t threads, bool deviceScopeLdsMemoryBarriers, bool deviceAtomicWorkgroupMemoryBarriers = false, std::span<const std::uint32_t> userData = {}) {
    return MslMain(MslSource(recompileProgram(code, threads, deviceScopeLdsMemoryBarriers, deviceAtomicWorkgroupMemoryBarriers, userData), "subgroup barrier"), "subgroup barrier");
}

void verifyMetalWaveBarriers() {
    const std::string wave = "simdgroup_barrier(mem_flags::mem_threadgroup);";
    const std::string group = "threadgroup_barrier(mem_flags::mem_threadgroup);";
    const auto barriers = [&](std::size_t waves, std::size_t groups) {
        return [=](const std::string& text) { return CountText(text, wave) == waves && CountText(text, group) == groups && CountText(text, "_barrier(") == waves + groups; };
    };
    const auto many = metalText(BranchedLdsStep, 256, false);
    const std::string manyMessage = "a wave32 Metal function in a workgroup of eight waves did not order its three LDS accesses with simdgroup barriers and its two s_barrier with threadgroup barriers";
    RequireMslText(many, ReplaceText(many, wave, group), manyMessage, barriers(3, 2));
    RequireMslText(many, ReplaceText(many, wave, ""), manyMessage, barriers(3, 2));
    RequireMslText(many, ReplaceText(many, group, wave), manyMessage, barriers(3, 2));
    const auto single = metalText(BranchedLdsStep, 32, false);
    RequireMslText(single, ReplaceText(single, group, wave), "a single-wave Metal function did not order its LDS accesses with threadgroup barriers only", barriers(0, 5));
}

void verifyMetalLdsFenceScope() {
    const std::string group = "atomic_thread_fence(mem_flags::mem_threadgroup, memory_order_seq_cst, thread_scope_threadgroup);";
    const std::string device = "atomic_thread_fence(mem_flags::mem_threadgroup, memory_order_seq_cst, thread_scope_device);";
    const auto only = [](const std::string& fence) {
        return [=](const std::string& text) { return CountText(text, fence) == 1 && CountText(text, "atomic_thread_fence(") == 1; };
    };
    const std::array<std::pair<const char*, std::span<const std::uint32_t>>, 4> programs{{{"ds_write_b8", LdsByteStore}, {"ds_write_b16", LdsHalfStore}, {"ds_add_u32", LdsAtomicAdd}, {"ds_max_f32", LdsAtomicMax}}};
    for (const auto& [name, code] : programs) {
        const auto inGroup = metalText(code, 128, false);
        const std::string groupMessage = std::string(name) + " did not order its Metal LDS update with one threadgroup-scope fence";
        RequireMslText(inGroup, ReplaceText(inGroup, group, device), groupMessage, only(group));
        RequireMslText(inGroup, ReplaceText(inGroup, group, ""), groupMessage, only(group));
        const auto inDevice = metalText(code, 128, true);
        RequireMslText(inDevice, ReplaceText(inDevice, device, group), std::string(name) + " with device-scope LDS memory barriers did not order its Metal LDS update with one device-scope fence", only(device));
    }
}

void verifyMetalLdsSubwordStores() {
    const std::array<std::tuple<const char*, std::span<const std::uint32_t>, std::string>, 2> programs{{{"ds_write_b8", LdsByteStore, ", 8u);"}, {"ds_write_b16", LdsHalfStore, ", 16u);"}}};
    for (const auto& [name, code, width] : programs) {
        const auto text = metalText(code, 128, false);
        RequireMslText(text, ReplaceText(text, "aps5_lds_store_part(", "atomic_fetch_and_explicit("), std::string(name) + " is not one store of its own width in the Metal text", [&](const std::string& body) {
            return CountText(body, "aps5_lds_store_part(") == 1 && CountText(body, width) == 1 && CountText(body, "atomic_fetch_") == 0;
        });
    }
}

void verifyMetalDeviceAtomicFence() {
    const std::array<std::uint32_t, 4> descriptor{0x1000u, 0u, 256u, 0x31016facu};
    const std::string buffers = "atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);";
    const std::string shared = "atomic_thread_fence(mem_flags::mem_threadgroup, memory_order_seq_cst, thread_scope_device);";
    const auto only = [](const std::string& fence) {
        return [=](const std::string& text) { return CountText(text, fence) == 1 && CountText(text, "atomic_thread_fence(") == 1; };
    };
    const std::array<std::pair<const char*, std::span<const std::uint32_t>>, 2> programs{{{"buffer_atomic_add", BufferAtomicAdd}, {"buffer_atomic_fmin", BufferAtomicFMin}}};
    for (const auto& [name, code] : programs) {
        const auto plain = metalText(code, 64, false, false, descriptor);
        const std::string message = std::string(name) + " was not followed by one device-memory fence in the Metal text";
        RequireMslText(plain, ReplaceText(plain, buffers, shared), message, only(buffers));
        RequireMslText(plain, ReplaceText(plain, buffers, ""), message, only(buffers));
        const auto workgroup = metalText(code, 64, false, true, descriptor);
        RequireMslText(workgroup, ReplaceText(workgroup, shared, buffers), std::string(name) + " with the workgroup-memory barrier flag was not followed by one threadgroup-memory fence in the Metal text", only(shared));
    }
}

}

int main() {
    try {
        verifyMetalWaveBarriers();
        verifyMetalLdsFenceScope();
        verifyMetalLdsSubwordStores();
        verifyMetalDeviceAtomicFence();
        std::puts("subgroup barrier tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
