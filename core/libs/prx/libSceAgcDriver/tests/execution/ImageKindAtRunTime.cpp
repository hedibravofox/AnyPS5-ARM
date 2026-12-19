#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureTiling.hpp"
#include "Recompiler.hpp"
#include "Optimization/RequestMemoryView.hpp"
#include "Optimization/ResourceProgram.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

enum class Mode { Uncached, Direct, Captured, Prepared };

constexpr std::uint32_t PushBytesForPushData = 128;
constexpr std::uint32_t PushBytesForStorageData = 0;
constexpr std::uint32_t PushBytesForConstants = 4;

constexpr std::uint32_t Threads = 32;
constexpr std::uint32_t Words = 8;
constexpr std::uint32_t ResultWord = 4;
constexpr std::uint32_t Size = 64;
constexpr std::uint32_t Slices = 12;
constexpr std::uint32_t Format16UNorm = 7;
constexpr std::uint32_t Format32Float = 22;
constexpr std::uint32_t TypeCube = 11;
constexpr std::uint32_t Type2DArray = 13;
constexpr std::uint32_t CompareEqual = 2;
constexpr float CodeScale = 65535.0f;

using Texture = std::array<std::uint8_t, Size * Size * 4 * Slices>;
alignas(256) std::array<std::uint32_t, Threads * Words> Buffer{};
alignas(8192) Texture UnormTexels{};
alignas(8192) Texture FloatTexels{};

alignas(256) constexpr std::array<std::uint32_t, 10> SampleCode{
    0x34020085, 0xe03c1000, 0x80000201, 0xbf8c3f70, 0xf09c0118, 0x00610602, 0xbf8c3f70, 0xe0701010, 0x80000601, 0xbf810000,
};

alignas(256) constexpr std::array<std::uint32_t, 10> CompareCode{
    0x34020085, 0xe0381000, 0x80000201, 0xbf8c3f70, 0xf0bc0118, 0x00610602, 0xbf8c3f70, 0xe0701010, 0x80000601, 0xbf810000,
};

struct Binding {
    const char* name;
    std::uint32_t type;
    std::uint32_t format;
};

constexpr std::array<Binding, 4> Bindings{{
    {"cube 16_UNORM", TypeCube, Format16UNorm},
    {"2D array 16_UNORM", Type2DArray, Format16UNorm},
    {"cube 32_FLOAT", TypeCube, Format32Float},
    {"2D array 32_FLOAT", Type2DArray, Format32Float},
}};

std::uint32_t SliceCode(std::uint32_t slice) {
    return (slice + 1u) * 1000u;
}

Texture& TexelsOf(std::uint32_t format) {
    return format == Format16UNorm ? UnormTexels : FloatTexels;
}

std::array<std::uint32_t, 8> TextureDescriptor(const Binding& binding) {
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(TexelsOf(binding.format).data()));
    return {
        static_cast<std::uint32_t>(address >> 8u),
        static_cast<std::uint32_t>((address >> 40u) & 0xffu) | (binding.format << 20u) | (((Size - 1u) & 3u) << 30u),
        ((Size - 1u) >> 2u) | ((Size - 1u) << 14u),
        0xfacu | (binding.type << 28u),
        Slices - 1u,
        0u,
        0u,
        0u,
    };
}

void FillTexture(std::uint32_t format) {
    auto& texels = TexelsOf(format);
    const auto surface = AgcDriver::Graphics::DescribeSurface(AgcDriver::Graphics::DecodeTextureResource(TextureDescriptor({"", Type2DArray, format})));
    Require(surface.layers == Slices && surface.guestBytes <= texels.size(), "image kind at run time: the slices do not fit the texel storage");
    const std::uint32_t texelBytes = format == Format16UNorm ? 2u : 4u;
    for (std::uint32_t slice = 0; slice < Slices; ++slice) {
        const auto value = format == Format16UNorm ? SliceCode(slice) : std::bit_cast<std::uint32_t>(static_cast<float>(SliceCode(slice)) / CodeScale);
        for (std::uint64_t offset = 0; offset < surface.layerBytes; offset += texelBytes) {
            std::copy_n(reinterpret_cast<const std::uint8_t*>(&value), texelBytes, &texels[surface.GuestLayerOffset(slice) + offset]);
        }
    }
}

float FaceOf(std::uint32_t tid) {
    return static_cast<float>(tid % 16u);
}

std::uint32_t ExpectedSlice(std::uint32_t type, float face) {
    const auto guest = static_cast<std::uint32_t>(face);
    if (type == TypeCube) return std::min(guest >> 3u, Slices / 6u - 1u) * 6u + std::min(guest & 7u, 5u);
    return std::min(guest, Slices - 1u);
}

ShaderRecompiler::SpirvContentHash Run(AgcDriver::VulkanDevice& device, std::span<const std::uint32_t> code, const std::array<std::uint32_t, 8>& texture, bool compare, Mode mode, std::uint32_t pushBytes) {
    std::vector<std::uint32_t> userData(16, 0u);
    const auto address = reinterpret_cast<std::uintptr_t>(Buffer.data());
    const std::array<std::uint32_t, 4> buffer{static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), static_cast<std::uint32_t>(Buffer.size() * 4u), 0x31016facu};
    const std::array<std::uint32_t, 4> sampler{(compare ? CompareEqual : 0u) << 12u, 0xfffu << 12u, 1u << 26u, 0u};
    std::copy(buffer.begin(), buffer.end(), userData.begin());
    std::copy(texture.begin(), texture.end(), userData.begin() + 4);
    std::copy(sampler.begin(), sampler.end(), userData.begin() + 12);
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Threads, 1, 1}, 0u, {false, false, false}, false, 1};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
        {32, 0, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0, 0, 0, pushBytes}
    };
    request.useCache = mode != Mode::Uncached;
    const auto result = [&] {
        if (mode == Mode::Uncached || mode == Mode::Direct) return ShaderRecompiler::Recompile(request);
        ShaderRecompiler::RequestMemoryView memoryView(request.context.memory);
        const auto runtime = memoryView.MakeRuntime(request.context.userData, request.shader.codeAddress);
        if (mode == Mode::Captured) return *ShaderRecompiler::Recompile(request, *ShaderRecompiler::CaptureResources(request, runtime));
        const auto handle = ShaderRecompiler::PrepareShader(request);
        const auto invocation = ShaderRecompiler::PreparedShaderInvocation::TryCreate(request, handle);
        Require(invocation.has_value(), "image kind at run time: the prepared shader refused its own request");
        return *invocation->Materialize(*invocation->Capture(runtime));
    }();
    const auto hash = result.spirv.ContentHash();
    device.Dispatch(result, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(code.data()));
    device.WaitIdle();
    return hash;
}

float ResultOf(std::uint32_t tid) {
    return std::bit_cast<float>(Buffer[tid * Words + ResultWord]);
}

void FillInput(bool compare, std::uint32_t type, float codeOffset) {
    Buffer.fill(0xdeadbeefu);
    for (std::uint32_t tid = 0; tid < Threads; ++tid) {
        std::uint32_t word = tid * Words;
        if (compare) Buffer[word++] = std::bit_cast<std::uint32_t>((static_cast<float>(SliceCode(ExpectedSlice(type, FaceOf(tid)))) + codeOffset) / CodeScale);
        Buffer[word++] = std::bit_cast<std::uint32_t>(1.5f);
        Buffer[word++] = std::bit_cast<std::uint32_t>(1.5f);
        Buffer[word] = std::bit_cast<std::uint32_t>(FaceOf(tid));
    }
}

void RequireShared(std::optional<ShaderRecompiler::SpirvContentHash>& shared, const ShaderRecompiler::SpirvContentHash& hash, bool registrationModules, const std::string& what) {
    if (registrationModules) return;
    if (!shared.has_value()) shared = hash;
    Require(*shared == hash, what + " built another module");
}

void CheckSample(AgcDriver::VulkanDevice& device, Mode mode, std::uint32_t pushBytes) {
    std::optional<ShaderRecompiler::SpirvContentHash> shared;
    for (std::uint32_t pass = 0; pass < 2u; ++pass) {
        for (const auto& binding : Bindings) {
            if (binding.format != Format32Float) continue;
            FillInput(false, binding.type, 0.0f);
            const auto hash = Run(device, SampleCode, TextureDescriptor(binding), false, mode, pushBytes);
            const auto what = std::string("image_sample_lz of a ") + binding.name + " with " + std::to_string(pushBytes) + " push bytes";
            for (std::uint32_t tid = 0; tid < Threads; ++tid) {
                const auto expected = static_cast<float>(SliceCode(ExpectedSlice(binding.type, FaceOf(tid)))) / CodeScale;
                Require(ResultOf(tid) == expected, what + ": layer coordinate " + std::to_string(FaceOf(tid)) + " read " + std::to_string(ResultOf(tid)) + ", expected " + std::to_string(expected));
            }
            RequireShared(shared, hash, device.Target().registrationModules || pushBytes == PushBytesForConstants, what);
        }
        FillInput(false, TypeCube, 0.0f);
        static_cast<void>(Run(device, SampleCode, {}, false, mode, pushBytes));
        for (std::uint32_t tid = 0; tid < Threads; ++tid) Require(ResultOf(tid) == 0.0f, "image_sample_lz of a null descriptor read " + std::to_string(ResultOf(tid)));
    }
}

void CheckCompare(AgcDriver::VulkanDevice& device, Mode mode, std::uint32_t pushBytes) {
    std::optional<ShaderRecompiler::SpirvContentHash> shared;
    for (const float offset : {0.0f, 0.4f, -0.4f, 1000.0f}) {
        for (const auto& binding : Bindings) {
            FillInput(true, binding.type, offset);
            const auto hash = Run(device, CompareCode, TextureDescriptor(binding), true, mode, pushBytes);
            const auto what = std::string("image_sample_c_lz of a ") + binding.name + " with the reference " + std::to_string(offset) + " codes off with " + std::to_string(pushBytes) + " push bytes";
            const float expected = offset == 0.0f || (std::abs(offset) < 0.5f && binding.format == Format16UNorm) ? 1.0f : 0.0f;
            for (std::uint32_t tid = 0; tid < Threads; ++tid) {
                Require(ResultOf(tid) == expected, what + ": layer coordinate " + std::to_string(FaceOf(tid)) + " gave " + std::to_string(ResultOf(tid)) + ", expected " + std::to_string(expected));
            }
            RequireShared(shared, hash, device.Target().registrationModules || pushBytes == PushBytesForConstants, what);
        }
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        FillTexture(Format16UNorm);
        FillTexture(Format32Float);
        for (const auto pushBytes : {PushBytesForPushData, PushBytesForStorageData, PushBytesForConstants}) {
            for (const auto mode : {Mode::Uncached, Mode::Direct, Mode::Captured, Mode::Prepared}) {
                CheckSample(*device, mode, pushBytes);
                CheckCompare(*device, mode, pushBytes);
            }
        }
        std::puts("image kind at run time tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
