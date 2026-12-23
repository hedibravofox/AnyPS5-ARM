#include "InternalShaderRecordings.hpp"
#include "prx/libSceAgcDriver/Execution/include/FrameGeneration.hpp"
#include "prx/libSceAgcDriver/Execution/include/Fsr1Upscaler.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/PerformanceOverlay.hpp"
#include "prx/libSceAgcDriver/Execution/include/PresentationPass.hpp"
#include "prx/libSceAgcDriver/Execution/include/PresentationUpscaler.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ColorTargetLayout.hpp"
#include "prx/libSceAgcDriver/Graphics/include/FirstSampleCopy.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GpuColorTransfer.hpp"
#include "prx/libSceAgcDriver/Graphics/include/InternalShader.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureFormat.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureDetiler.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureSwizzleEquations.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureTiling.hpp"
#include "prx/libSceAgcDriver/Graphics/shaders/DepthToStorage_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/DepthToStorage_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/DispatchArguments_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/DispatchArguments_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/HtileClearApply_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/HtileClearApply_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/MeshArguments_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/MeshArguments_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/PresentationPassVert_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/PresentationPassVert_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/SampleCounter_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/SampleCounter_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/SampleDumps_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/SampleDumps_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/SplitSelect_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/SplitSelect_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/StagingCopyBackBound_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/StagingCopyBackBound_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/StagingCopyBack_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/StagingCopyBack_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/StorePageGather_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/StorePageGather_spv.h"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace AgcDriver {

struct VulkanDeviceTestAccess {
    static Graphics::Context ContextOf(const VulkanDevice& device) { return device.graphicsContext(); }
};

}

namespace {

using namespace AgcDriver::Graphics;

constexpr std::uint32_t Sentinel = 0xcdcdcdcdu;

class Random {
public:
    explicit Random(std::uint32_t seed) : state(seed) {}
    std::uint32_t Next() {
        state = state * 1664525u + 1013904223u;
        return (state >> 16u) | (state << 16u);
    }

private:
    std::uint32_t state;
};

void submit(const Context& context, CommandBatch& batch) {
    const VkMemoryBarrier toHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    context.Function<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(batch.Handle(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0, nullptr);
    batch.SubmitAndWait();
}

void same(const std::vector<std::uint32_t>& got, const std::vector<std::uint32_t>& want, const std::string& what) {
    Require(got.size() == want.size(), (what + ": the sizes differ").c_str());
    for (std::size_t i = 0; i < got.size(); ++i) {
        if (got[i] == want[i]) continue;
        char text[96];
        std::snprintf(text, sizeof(text), ": word %zu is 0x%08x, not 0x%08x", i, got[i], want[i]);
        Require(false, (what + text).c_str());
    }
}

void select(const char* language) {
    Require(setenv("APS5_INTERNAL_SHADERS", language, 1) == 0, "setenv failed");
}

struct Bc1Case {
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t pitchBlocks;
    std::uint32_t sourceWord;
    std::uint32_t destinationWord;
};

std::array<std::uint32_t, 3> expand565(std::uint32_t color) {
    const auto red = (color >> 11u) & 31u;
    const auto green = (color >> 5u) & 63u;
    const auto blue = color & 31u;
    return {(red << 3u) | (red >> 2u), (green << 2u) | (green >> 4u), (blue << 3u) | (blue >> 2u)};
}

std::uint32_t bc1Texel(std::uint32_t endpoints, std::uint32_t selector) {
    const auto first = endpoints & 0xffffu;
    const auto second = endpoints >> 16u;
    const auto a = expand565(first);
    const auto b = expand565(second);
    if (first <= second && selector == 3u) return 0u;
    std::uint32_t texel = 0xff000000u;
    for (std::uint32_t channel = 0; channel < 3u; ++channel) {
        std::uint32_t value = selector == 0u ? a[channel] : b[channel];
        if (selector == 2u) value = first > second ? (43u * a[channel] + 21u * b[channel] + 32u) >> 6u : (a[channel] + b[channel] + 1u) >> 1u;
        if (selector == 3u) value = (21u * a[channel] + 43u * b[channel] + 32u) >> 6u;
        texel |= value << (channel * 8u);
    }
    return texel;
}

std::vector<std::uint32_t> bc1Reference(const Bc1Case& test, const std::vector<std::uint32_t>& source, std::size_t words) {
    std::vector<std::uint32_t> result(words, Sentinel);
    for (std::uint32_t row = 0; row < test.height; ++row) {
        for (std::uint32_t column = 0; column < test.width; ++column) {
            const auto encoded = test.sourceWord + (row * test.pitchBlocks + column) * 2u;
            for (std::uint32_t texel = 0; texel < 16u; ++texel) {
                const auto at = test.destinationWord + (row * 4u + texel / 4u) * test.pitchBlocks * 4u + column * 4u + texel % 4u;
                result[at] = bc1Texel(source[encoded], (source[encoded + 1u] >> (texel * 2u)) & 3u);
            }
        }
    }
    return result;
}

std::vector<std::uint32_t> decodeBc1(const Context& context, const char* language, const Bc1Case& test, const std::vector<std::uint32_t>& source, std::size_t words) {
    select(language);
    Buffer encoded(context, source.size() * sizeof(std::uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer decoded(context, words * sizeof(std::uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    std::memcpy(encoded.Bytes().data(), source.data(), source.size() * sizeof(std::uint32_t));
    std::memset(decoded.Bytes().data(), 0xcd, decoded.Bytes().size());
    TileMipLayout layout{};
    layout.width = test.width;
    layout.height = test.height;
    layout.pitchBytes = test.pitchBlocks * 8u;
    TextureDetiler detiler(context);
    CommandBatch batch(context);
    detiler.BeginBatch();
    detiler.DispatchBc1Decode(batch.Handle(), encoded.Handle(), test.sourceWord * sizeof(std::uint32_t), decoded.Handle(), test.destinationWord * sizeof(std::uint32_t), layout);
    submit(context, batch);
    std::vector<std::uint32_t> result(words);
    std::memcpy(result.data(), decoded.Bytes().data(), words * sizeof(std::uint32_t));
    return result;
}

void bc1Decode(const Context& context) {
    constexpr std::array<Bc1Case, 5> cases{{{1, 1, 1, 0, 0}, {7, 5, 8, 0, 0}, {64, 3, 64, 1, 3}, {65, 9, 80, 5, 7}, {200, 33, 256, 130, 66}}};
    Random random(0x9e3779b9u);
    std::array<std::array<std::uint32_t, 4>, 2> seen{};
    for (const auto& test : cases) {
        std::vector<std::uint32_t> source(test.sourceWord + test.pitchBlocks * test.height * 2u);
        for (std::size_t i = 0; i < source.size(); ++i) source[i] = random.Next();
        for (std::uint32_t block = 0; block < test.pitchBlocks * test.height; block += 7u) source[test.sourceWord + block * 2u] = (source[test.sourceWord + block * 2u] & 0xffffu) * 0x10001u;
        for (std::uint32_t row = 0; row < test.height; ++row) {
            for (std::uint32_t column = 0; column < test.width; ++column) {
                const auto* block = &source[test.sourceWord + (row * test.pitchBlocks + column) * 2u];
                for (std::uint32_t texel = 0; texel < 16u; ++texel) ++seen[(block[0] & 0xffffu) > (block[0] >> 16u)][(block[1] >> (texel * 2u)) & 3u];
            }
        }
        const auto words = static_cast<std::size_t>(test.destinationWord) + test.pitchBlocks * test.height * 16u + 4u;
        const auto what = "BC1 decode of " + std::to_string(test.width) + "x" + std::to_string(test.height) + " blocks";
        const auto msl = decodeBc1(context, "msl", test, source, words);
        same(msl, decodeBc1(context, "spirv", test, source, words), what + ", MSL against SPIR-V");
        same(msl, bc1Reference(test, source, words), what + ", MSL against the reference");
    }
    for (const auto& mode : seen) {
        for (const auto count : mode) Require(count != 0u, "the BC1 blocks miss a mode or an index value");
    }
}

using Words = std::vector<std::uint32_t>;

enum class Lane {
    Byte,
    TenBit,
    Half
};

bool recordOutputs = false;

Lane laneOf(VkFormat format) {
    if (format == VK_FORMAT_R16G16B16A16_SFLOAT) return Lane::Half;
    return format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? Lane::TenBit : Lane::Byte;
}

std::uint32_t furthestLane(std::uint32_t a, std::uint32_t b, Lane lane) {
    const std::uint32_t bits = lane == Lane::Half ? 16u : lane == Lane::TenBit ? 10u : 8u;
    std::uint32_t furthest = 0;
    for (std::uint32_t shift = 0; shift < 32u; shift += bits) {
        const auto x = static_cast<std::int32_t>(a >> shift & ((1u << bits) - 1u));
        const auto y = static_cast<std::int32_t>(b >> shift & ((1u << bits) - 1u));
        furthest = std::max(furthest, static_cast<std::uint32_t>(std::abs(x - y)));
    }
    return furthest;
}

void matchesRecording(const Words& words, const std::string& name, Lane lane) {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const auto word : words) hash = (hash ^ word) * 0x100000001b3ull;
    std::array<std::uint32_t, RecordedWords> samples{};
    for (std::size_t i = 0; i < samples.size(); ++i) samples[i] = words[(2u * i + 1u) * words.size() / (2u * samples.size())];
    if (recordOutputs) {
        std::printf("    {\"%s\", 0x%016llxull, {", name.c_str(), static_cast<unsigned long long>(hash));
        for (std::size_t i = 0; i < samples.size(); ++i) std::printf("%s0x%08xu", i == 0 ? "" : ", ", samples[i]);
        std::puts("}},");
        return;
    }
    const auto found = std::find_if(InternalShaderRecordings.begin(), InternalShaderRecordings.end(), [&](const auto& entry) { return name == entry.name; });
    Require(found != InternalShaderRecordings.end(), (name + " has no recorded output").c_str());
    if (found->hash == hash) return;
    std::uint32_t furthest = 0;
    for (std::size_t i = 0; i < samples.size(); ++i) furthest = std::max(furthest, furthestLane(samples[i], found->words[i], lane));
    const auto distance = name + " differs from the output recorded on " + RecordedOn + ", by " + std::to_string(furthest) + " ULP in the recorded samples";
    Require(furthest <= AllowedUlps, distance.c_str());
    std::cout << distance << ", " << AllowedUlps << " allowed\n";
}

Words randomWords(Random& random, std::size_t count) {
    Words words(count);
    for (auto& word : words) word = random.Next();
    return words;
}

void repack(const Context& context) {
    struct Case {
        TextureRepack mode;
        std::uint64_t source;
        std::uint64_t destination;
        std::uint64_t bytes;
        bool inPlace;
    };
    using enum TextureRepack;
    constexpr std::array<Case, 9> cases{{
        {Float10_11_11, 0, 0, 4, false}, {Float10_11_11, 20, 40, 300000, false}, {Float10_11_11, 132, 132, 4096, true},
        {DepthToFloat, 0, 8, 300000, false}, {DepthToFloat, 36, 36, 1024, true},
        {Rotate1_5_5_5, 0, 0, 2, false}, {Rotate1_5_5_5, 18, 38, 1000, false}, {Rotate1_5_5_5, 22, 54, 270001 * 2, false}, {Rotate1_5_5_5, 34, 34, 2, true},
    }};
    Random random(0x51ed270bu);
    for (const auto& test : cases) {
        const auto count = static_cast<std::size_t>((std::max(test.source, test.destination) + test.bytes + 3u) / 4u + 2u);
        auto source = randomWords(random, count);
        source[test.source / 4u] &= 0xff000000u;
        const auto before = test.inPlace ? source : randomWords(random, count);
        const auto run = [&](const char* language) {
            select(language);
            Buffer from(context, count * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            Buffer to(context, count * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            std::memcpy(from.Bytes().data(), source.data(), count * 4u);
            std::memcpy(to.Bytes().data(), before.data(), count * 4u);
            auto& target = test.inPlace ? from : to;
            TextureDetiler detiler(context);
            CommandBatch batch(context);
            detiler.BeginBatch();
            detiler.DispatchRepack(batch.Handle(), from.Handle(), test.source, target.Handle(), test.destination, test.bytes, test.mode);
            submit(context, batch);
            Words result(count);
            std::memcpy(result.data(), target.Bytes().data(), count * 4u);
            return result;
        };
        auto want = before;
        if (test.mode == Rotate1_5_5_5) {
            for (std::uint64_t at = 0; at < test.bytes; at += 2u) {
                std::uint16_t texel = 0;
                std::memcpy(&texel, reinterpret_cast<const std::byte*>(source.data()) + test.source + at, 2u);
                texel = std::rotr(texel, 1);
                std::memcpy(reinterpret_cast<std::byte*>(want.data()) + test.destination + at, &texel, 2u);
            }
        } else {
            for (std::uint64_t word = 0; word < test.bytes / 4u; ++word) {
                const auto value = source[test.source / 4u + word];
                auto& result = want[test.destination / 4u + word];
                if (test.mode == Float10_11_11) result = (value >> 21u) | (((value >> 10u) & 0x7ffu) << 11u) | (value << 22u);
                else result = std::bit_cast<std::uint32_t>(static_cast<float>(value & 0xffffffu) / 16777216.0f) + ((value & 0xffffffu) != 0u);
            }
        }
        const auto what = "repack mode " + std::to_string(static_cast<std::uint32_t>(test.mode)) + " of " + std::to_string(test.bytes) + " bytes";
        const auto msl = run("msl");
        same(msl, run("spirv"), what + ", MSL against SPIR-V");
        same(msl, want, what + ", MSL against the reference");
    }
}

class PushProgram {
public:
    PushProgram(const Context& context, const char* language, std::string_view msl, std::span<const std::uint32_t> spirv, std::uint32_t pushBytes, std::array<std::uint32_t, 3> workgroup = {1, 1, 1}, const std::vector<std::vector<VkDescriptorType>>& bindings = {}) : context(context), pushBytes(pushBytes) {
        select(language);
        std::vector<VkDescriptorPoolSize> sizes;
        for (const auto& set : bindings) {
            std::vector<VkDescriptorSetLayoutBinding> entries;
            for (const auto type : set) {
                entries.push_back({static_cast<std::uint32_t>(entries.size()), type, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
                sizes.push_back({type, 1});
            }
            VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            info.bindingCount = static_cast<std::uint32_t>(entries.size());
            info.pBindings = entries.data();
            Check(context.Function<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout")(context.device, &info, nullptr, &setLayouts.emplace_back()), "vkCreateDescriptorSetLayout");
        }
        if (!setLayouts.empty()) {
            const auto count = static_cast<std::uint32_t>(setLayouts.size());
            VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            poolInfo.maxSets = count;
            poolInfo.poolSizeCount = static_cast<std::uint32_t>(sizes.size());
            poolInfo.pPoolSizes = sizes.data();
            Check(context.Function<PFN_vkCreateDescriptorPool>("vkCreateDescriptorPool")(context.device, &poolInfo, nullptr, &pool), "vkCreateDescriptorPool");
            VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            allocation.descriptorPool = pool;
            allocation.descriptorSetCount = count;
            allocation.pSetLayouts = setLayouts.data();
            sets.resize(count);
            Check(context.Function<PFN_vkAllocateDescriptorSets>("vkAllocateDescriptorSets")(context.device, &allocation, sets.data()), "vkAllocateDescriptorSets");
        }
        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = static_cast<std::uint32_t>(setLayouts.size());
        layoutInfo.pSetLayouts = setLayouts.data();
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &push;
        Check(context.Function<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout")(context.device, &layoutInfo, nullptr, &layout), "vkCreatePipelineLayout");
        const auto module = CreateInternalShader(context, msl, workgroup, spirv, "vkCreateShaderModule");
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr};
        info.layout = layout;
        const auto result = context.Function<PFN_vkCreateComputePipelines>("vkCreateComputePipelines")(context.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
        context.Function<PFN_vkDestroyShaderModule>("vkDestroyShaderModule")(context.device, module, nullptr);
        Check(result, "vkCreateComputePipelines");
    }
    ~PushProgram() {
        context.Function<PFN_vkDestroyPipeline>("vkDestroyPipeline")(context.device, pipeline, nullptr);
        context.Function<PFN_vkDestroyPipelineLayout>("vkDestroyPipelineLayout")(context.device, layout, nullptr);
        context.Function<PFN_vkDestroyDescriptorPool>("vkDestroyDescriptorPool")(context.device, pool, nullptr);
        for (const auto set : setLayouts) context.Function<PFN_vkDestroyDescriptorSetLayout>("vkDestroyDescriptorSetLayout")(context.device, set, nullptr);
    }
    PushProgram(const PushProgram&) = delete;
    PushProgram& operator=(const PushProgram&) = delete;

    void Bind(std::uint32_t set, std::uint32_t binding, VkDescriptorType type, VkImageView view) const {
        const VkDescriptorImageInfo image{VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
        write(set, binding, type, &image, nullptr);
    }

    void Bind(std::uint32_t set, std::uint32_t binding, const Buffer& buffer) const {
        const VkDescriptorBufferInfo info{buffer.Handle(), 0, VK_WHOLE_SIZE};
        write(set, binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info);
    }

    void Record(VkCommandBuffer commands, const Words& push, std::array<std::uint32_t, 3> groups) const {
        Require(push.size() * 4u == pushBytes, "the push data has the wrong size");
        context.BindComputePipeline(commands, pipeline);
        if (!sets.empty()) context.Function<PFN_vkCmdBindDescriptorSets>("vkCmdBindDescriptorSets")(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, static_cast<std::uint32_t>(sets.size()), sets.data(), 0, nullptr);
        context.Function<PFN_vkCmdPushConstants>("vkCmdPushConstants")(commands, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes, push.data());
        context.Function<PFN_vkCmdDispatch>("vkCmdDispatch")(commands, groups[0], groups[1], groups[2]);
    }

    Words Run(Buffer& memory, const Words& before, const Words& push, std::array<std::uint32_t, 3> groups = {1, 1, 1}) const {
        std::memcpy(memory.Bytes().data(), before.data(), before.size() * 4u);
        CommandBatch batch(context);
        Record(batch.Handle(), push, groups);
        submit(context, batch);
        Words result(before.size());
        std::memcpy(result.data(), memory.Bytes().data(), result.size() * 4u);
        return result;
    }

private:
    void write(std::uint32_t set, std::uint32_t binding, VkDescriptorType type, const VkDescriptorImageInfo* image, const VkDescriptorBufferInfo* buffer) const {
        const VkWriteDescriptorSet info{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[set], binding, 0, 1, type, image, buffer, nullptr};
        context.Function<PFN_vkUpdateDescriptorSets>("vkUpdateDescriptorSets")(context.device, 1, &info, 0, nullptr);
    }

    const Context& context;
    std::uint32_t pushBytes;
    std::vector<VkDescriptorSetLayout> setLayouts;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
};

constexpr std::size_t ArenaWords = 1024;

struct PushCase {
    Words memory;
    Words push;
};

void comparePrograms(const Context& context, const std::string& name, std::string_view msl, std::span<const std::uint32_t> spirv, std::uint32_t pushBytes, const std::function<std::vector<PushCase>(std::uint64_t)>& cases, const std::function<void(std::uint32_t*, const Words&)>& reference) {
    const PushProgram metal(context, "msl", msl, spirv, pushBytes);
    const PushProgram translated(context, "spirv", msl, spirv, pushBytes);
    Buffer memory(context, ArenaWords * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    const auto tests = cases(memory.DeviceAddress());
    Require(!tests.empty(), "a program has no cases");
    for (std::size_t index = 0; index < tests.size(); ++index) {
        const auto& test = tests[index];
        const auto what = name + " case " + std::to_string(index);
        const auto got = metal.Run(memory, test.memory, test.push);
        same(got, translated.Run(memory, test.memory, test.push), what + ", MSL against SPIR-V");
        auto want = test.memory;
        reference(want.data(), test.push);
        same(got, want, what + ", MSL against the reference");
    }
}

constexpr std::uint32_t SecondWord = 256;
constexpr std::uint32_t ThirdWord = 512;

Words addresses(std::uint64_t base, std::uint32_t first, std::uint32_t second) {
    const auto a = base + first * 4u;
    const auto b = base + second * 4u;
    return {static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(a >> 32u), static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(b >> 32u)};
}

void dispatchArguments(const Context& context) {
    comparePrograms(context, "dispatch arguments", DISPATCH_ARGUMENTS_MSL, DISPATCH_ARGUMENTS_SPV, 48, [](std::uint64_t base) {
        std::vector<PushCase> cases;
        Random random(0x2545f491u);
        for (std::uint32_t index = 0; index < 96; ++index) {
            PushCase test{randomWords(random, ArenaWords), addresses(base, 3, SecondWord + 1u)};
            for (std::uint32_t axis = 0; axis < 3u; ++axis) test.memory[3u + axis] = index % 8u == 7u ? random.Next() : random.Next() % 130u;
            for (std::uint32_t axis = 0; axis < 3u; ++axis) test.push.push_back(index % 3u == 0u ? 64u : 65535u);
            test.push.push_back(index % 2u);
            for (std::uint32_t axis = 0; axis < 3u; ++axis) test.push.push_back(1u + random.Next() % 64u);
            test.push.push_back(0u);
            cases.push_back(std::move(test));
        }
        for (const auto threads : {0u, 1u}) {
            for (std::uint32_t reduced = 0; reduced < 4u; ++reduced) {
                PushCase test{randomWords(random, ArenaWords), addresses(base, 3, SecondWord + 1u)};
                for (std::uint32_t axis = 0; axis < 3u; ++axis) {
                    const auto count = 5u + axis;
                    test.memory[3u + axis] = threads != 0u ? count * 8u - axis : count;
                    test.push.push_back(axis + 1u == reduced ? count - 1u : count);
                }
                test.push.insert(test.push.end(), {threads, 8u, 8u, 8u, 0u});
                cases.push_back(std::move(test));
            }
        }
        return cases;
    }, [](std::uint32_t* memory, const Words& push) {
        const auto* source = memory + 3u;
        auto* target = memory + SecondWord + 1u;
        std::array<std::uint64_t, 3> counts{source[0], source[1], source[2]};
        if (push[7] != 0u) {
            for (std::uint32_t axis = 0; axis < 3u; ++axis) {
                target[3u + axis] = source[axis];
                counts[axis] = (counts[axis] + push[8u + axis] - 1u) / push[8u + axis];
            }
        }
        const bool valid = counts[0] <= push[4] && counts[1] <= push[5] && counts[2] <= push[6];
        for (std::uint32_t axis = 0; axis < 3u; ++axis) target[axis] = valid ? static_cast<std::uint32_t>(counts[axis]) : 0u;
    });
}

void meshArguments(const Context& context) {
    comparePrograms(context, "mesh arguments", MESH_ARGUMENTS_MSL, MESH_ARGUMENTS_SPV, 48, [](std::uint64_t base) {
        std::vector<PushCase> cases;
        Random random(0x7f4a7c15u);
        for (std::uint32_t index = 0; index < 128; ++index) {
            PushCase test{randomWords(random, ArenaWords), addresses(base, 5, SecondWord + 3u)};
            test.memory[5] = index % 16u == 15u ? random.Next() : random.Next() % 600u;
            test.memory[6] = random.Next() % 5u;
            test.memory[7] = random.Next() % 700u;
            const auto inputSize = 1u + random.Next() % 4u;
            for (const auto value : {random.Next() % 1000u, inputSize, 1u + random.Next() % inputSize, 1u + random.Next() % 40u, 1u + random.Next() % 300u, 1u + random.Next() % 5u, 1u + random.Next() % 400u, index % 2u}) test.push.push_back(value);
            cases.push_back(std::move(test));
        }
        struct Limit {
            std::uint32_t count, instances, first, indexCount, maxGroups, maxInstances, maxTotal;
        };
        constexpr std::array<Limit, 11> limits{{
            {100, 4, 0, 1000, 9, 4, 36}, {100, 4, 0, 1000, 8, 4, 36}, {100, 4, 0, 1000, 9, 3, 36}, {100, 4, 0, 1000, 9, 4, 35},
            {3, 4, 0, 1000, 9, 4, 36}, {2, 4, 0, 1000, 9, 4, 36}, {100, 0, 0, 1000, 9, 4, 36},
            {100, 4, 997, 1000, 9, 4, 36}, {100, 4, 998, 1000, 9, 4, 36}, {100, 4, 999, 1000, 9, 4, 36}, {100, 4, 1000, 1000, 9, 4, 36},
        }};
        for (const auto& limit : limits) {
            PushCase test{randomWords(random, ArenaWords), addresses(base, 5, SecondWord + 3u)};
            test.memory[5] = limit.count;
            test.memory[6] = limit.instances;
            test.memory[7] = limit.first;
            test.push.insert(test.push.end(), {limit.indexCount, 3u, 3u, 4u, limit.maxGroups, limit.maxInstances, limit.maxTotal, 0u});
            cases.push_back(std::move(test));
        }
        return cases;
    }, [](std::uint32_t* memory, const Words& push) {
        const auto* record = memory + 5u;
        auto* target = memory + SecondWord + 3u;
        const auto instances = record[1];
        const auto first = push[11] != 0u ? 0u : record[2];
        const auto effective = first < push[4] ? std::min(record[0], push[4] - first) : 0u;
        std::uint64_t groups = 0;
        if (effective >= push[5] && instances != 0u) groups = (effective - push[5]) / push[6] / push[7] + 1u;
        if (groups > push[8] || instances > push[9] || groups * instances > push[10]) groups = 0;
        target[0] = static_cast<std::uint32_t>(groups);
        target[1] = groups != 0 ? instances : 0u;
        target[2] = groups != 0;
        target[3] = effective;
        target[4] = first;
    });
}

std::uint64_t foldSamples(const std::uint32_t* counter, std::uint64_t total, std::uint32_t begin, std::uint32_t end) {
    for (auto segment = begin; segment < end; ++segment) total += counter[4u + 2u * segment] | static_cast<std::uint64_t>(counter[5u + 2u * segment]) << 32u;
    return total;
}

void storeTotal(std::uint32_t* counter, std::uint64_t total) {
    counter[0] = static_cast<std::uint32_t>(total);
    counter[1] = static_cast<std::uint32_t>(total >> 32u);
}

void sampleCounter(const Context& context) {
    comparePrograms(context, "sample counter", SAMPLE_COUNTER_MSL, SAMPLE_COUNTER_SPV, 28, [](std::uint64_t base) {
        std::vector<PushCase> cases;
        Random random(0x1b873593u);
        for (const auto blocks : {0u, 1u, 0x8000u, 0xa0a4u, 0xffffu}) {
            for (const auto store : {0u, 1u, 2u, 3u}) {
                for (const auto count : {0u, 1u, 2u, 37u}) {
                    PushCase test{randomWords(random, ArenaWords), addresses(base, 2, SecondWord)};
                    if (count == 1u) test.memory[2] = test.memory[6] = 0xffffffffu;
                    test.push.insert(test.push.end(), {count, store, blocks});
                    cases.push_back(std::move(test));
                }
            }
        }
        return cases;
    }, [](std::uint32_t* memory, const Words& push) {
        auto* counter = memory + 2u;
        auto* target = memory + SecondWord;
        const auto store = push[5];
        const auto total = foldSamples(counter, counter[0] | static_cast<std::uint64_t>(counter[1]) << 32u, 0, push[4]);
        bool first = true;
        for (std::uint32_t db = 0; db < 16u; ++db) {
            if ((push[6] >> db & 1u) == 0u) continue;
            if (store == 1u) target[db * 4u + 1u] = first ? static_cast<std::uint32_t>(total >> 32u) & 0x7fffffffu : 0u;
            if (store == 2u) target[db * 4u + 1u] |= 0x80000000u;
            if (store == 3u) target[db * 4u] = first ? static_cast<std::uint32_t>(total) : 0u;
            first = false;
        }
        if (store == 0u || store == 3u) storeTotal(counter, total);
    });
}

void sampleDumps(const Context& context) {
    constexpr std::uint32_t Dumps = 5;
    comparePrograms(context, "sample dumps", SAMPLE_DUMPS_MSL, SAMPLE_DUMPS_SPV, 36, [](std::uint64_t base) {
        std::vector<PushCase> cases;
        Random random(0x85ebca6bu);
        constexpr std::array<std::uint32_t, Dumps> blocks{0xffffu, 0x8000u, 0u, 0xa0a4u, 1u};
        constexpr std::array<std::uint32_t, Dumps> ends{3u, 3u, 8u, 20u, 21u};
        for (const auto phase : {0u, 1u, 2u}) {
            for (const auto first : {0u, 1u}) {
                for (const auto count : {0u, 1u, 4u}) {
                    PushCase test{randomWords(random, ArenaWords), addresses(base, 2, SecondWord)};
                    for (std::uint32_t dump = 0; dump < Dumps; ++dump) {
                        const auto target = base + (ThirdWord + dump * 64u) * 4u;
                        const std::array<std::uint32_t, 4> entry{static_cast<std::uint32_t>(target), static_cast<std::uint32_t>(target >> 32u), ends[dump], blocks[dump]};
                        std::copy(entry.begin(), entry.end(), test.memory.begin() + SecondWord + dump * 4u);
                    }
                    test.push.insert(test.push.end(), {first, count, first, 25u, phase});
                    cases.push_back(std::move(test));
                }
            }
        }
        return cases;
    }, [](std::uint32_t* memory, const Words& push) {
        auto* counter = memory + 2u;
        auto total = counter[0] | static_cast<std::uint64_t>(counter[1]) << 32u;
        auto segment = push[6];
        for (auto dump = push[4]; dump < push[4] + push[5]; ++dump) {
            const auto end = std::max(segment, memory[SecondWord + dump * 4u + 2u]);
            total = foldSamples(counter, total, segment, end);
            segment = end;
            auto* target = memory + ThirdWord + dump * 64u;
            bool first = true;
            for (std::uint32_t db = 0; db < 16u; ++db) {
                if ((memory[SecondWord + dump * 4u + 3u] >> db & 1u) == 0u) continue;
                const auto value = first ? total : 0u;
                if (push[8] == 0u) target[db * 4u + 1u] = static_cast<std::uint32_t>(value >> 32u) & 0x7fffffffu;
                if (push[8] == 1u) target[db * 4u] = static_cast<std::uint32_t>(value);
                if (push[8] == 2u) target[db * 4u + 1u] = static_cast<std::uint32_t>(value >> 32u) | 0x80000000u;
                first = false;
            }
        }
        if (push[8] == 2u || push[5] == 0u) storeTotal(counter, foldSamples(counter, total, segment, push[7]));
    });
}

class Target {
public:
    Target(const Context& context, VkFormat format, VkExtent2D extent, VkImageUsageFlags usage, std::uint32_t samples = 1, VkImageCreateFlags flags = 0) : context(context) {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {extent.width, extent.height, 1};
        info.mipLevels = 1;
        info.arrayLayers = 1;
        info.flags = flags;
        info.samples = static_cast<VkSampleCountFlagBits>(samples);
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = usage;
        Check(context.Function<PFN_vkCreateImage>("vkCreateImage")(context.device, &info, nullptr, &image), "vkCreateImage");
        VkMemoryRequirements requirements{};
        context.Function<PFN_vkGetImageMemoryRequirements>("vkGetImageMemoryRequirements")(context.device, image, &requirements);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = context.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        Check(context.Function<PFN_vkAllocateMemory>("vkAllocateMemory")(context.device, &allocation, nullptr, &memory), "vkAllocateMemory");
        Check(context.Function<PFN_vkBindImageMemory>("vkBindImageMemory")(context.device, image, memory, 0), "vkBindImageMemory");
    }
    ~Target() {
        context.Function<PFN_vkDestroyImage>("vkDestroyImage")(context.device, image, nullptr);
        context.Function<PFN_vkFreeMemory>("vkFreeMemory")(context.device, memory, nullptr);
    }
    Target(const Target&) = delete;
    Target& operator=(const Target&) = delete;
    VkImage Handle() const { return image; }

private:
    const Context& context;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
};

void transition(const Context& context, VkCommandBuffer commands, VkImage image, VkImageLayout from, VkImageLayout to, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {aspect, 0, 1, 0, 1};
    context.Function<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void performanceOverlay(const Context& context) {
    using AgcDriver::OverlayRect;
    struct Case {
        VkFormat format;
        std::uint32_t texelWords;
        VkExtent2D extent;
        OverlayRect bounds;
        bool opaque;
    };
    constexpr std::array<Case, 5> cases{{
        {VK_FORMAT_R8G8B8A8_UNORM, 1, {257, 131}, {0, 0, 257, 131}, true},
        {VK_FORMAT_R8G8B8A8_UNORM, 1, {1920, 1080}, {40, 24, 700, 511}, true},
        {VK_FORMAT_R8G8B8A8_UNORM, 1, {640, 359}, {0, 0, 640, 359}, false},
        {VK_FORMAT_B8G8R8A8_SRGB, 1, {333, 222}, {5, 3, 320, 210}, false},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {333, 222}, {0, 0, 333, 222}, false},
    }};
    constexpr std::array<std::uint32_t, 5> opaqueColors{1, 2, 4, 5, 6};
    constexpr std::array<std::uint32_t, 9> allColors{0, 1, 2, 3, 4, 5, 6, 7, 0xffffffffu};
    constexpr std::uint32_t Background = 0xff804020u;
    Random random(0x3c6ef372u);
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto& test = cases[index];
        const auto width = static_cast<std::int32_t>(test.extent.width);
        const auto height = static_cast<std::int32_t>(test.extent.height);
        AgcDriver::OverlayLayout layout;
        layout.bounds = test.bounds;
        for (std::uint32_t rect = 0; rect < 180; ++rect) {
            const auto color = test.opaque ? opaqueColors[rect % opaqueColors.size()] : allColors[rect % allColors.size()];
            const auto pick = [&](std::int32_t limit) { return static_cast<std::int32_t>(random.Next() % static_cast<std::uint32_t>(limit)); };
            layout.rects.push_back({pick(width + 20) - 20, pick(height + 20) - 20, 1 + pick(60), 1 + pick(40), color});
        }
        const auto words = static_cast<std::size_t>(test.extent.width) * test.extent.height * test.texelWords;
        const auto run = [&](const char* language) {
            select(language);
            AgcDriver::PerformanceOverlay overlay(context, 1);
            Target target(context, test.format, test.extent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            Buffer readback(context, words * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            CommandBatch batch(context);
            transition(context, batch.Handle(), target.Handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            const VkClearColorValue clear{{32.0f / 255.0f, 64.0f / 255.0f, 128.0f / 255.0f, 1.0f}};
            const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            context.Function<PFN_vkCmdClearColorImage>("vkCmdClearColorImage")(batch.Handle(), target.Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
            overlay.RecordRects(batch.Handle(), 0, target.Handle(), test.format, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, test.extent, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {test.extent.width, test.extent.height, 1};
            context.Function<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(batch.Handle(), target.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.Handle(), 1, &copy);
            submit(context, batch);
            overlay.Release(0);
            Words result(words);
            std::memcpy(result.data(), readback.Bytes().data(), words * 4u);
            return result;
        };
        const auto what = "performance overlay case " + std::to_string(index);
        const auto msl = run("msl");
        same(msl, run("spirv"), what + ", MSL against SPIR-V");
        if (!test.opaque) continue;
        Words want(words, Background);
        const auto palette = AgcDriver::OverlayPalette(test.format, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        for (const auto& rect : layout.rects) {
            std::uint32_t texel = 0xff000000u;
            for (std::uint32_t channel = 0; channel < 3u; ++channel) texel |= static_cast<std::uint32_t>(palette[rect.color][channel] * 255.0f + 0.5f) << (channel * 8u);
            for (auto y = std::max(rect.y, test.bounds.y); y < std::min(rect.y + rect.height, test.bounds.y + test.bounds.height); ++y) {
                for (auto x = std::max(rect.x, test.bounds.x); x < std::min(rect.x + rect.width, test.bounds.x + test.bounds.width); ++x) want[static_cast<std::size_t>(y) * test.extent.width + static_cast<std::size_t>(x)] = texel;
            }
        }
        same(msl, want, what + ", MSL against the reference");
    }
}

void copyImage(const Context& context, VkCommandBuffer commands, const Buffer& buffer, const Target& image, VkExtent2D extent, bool upload, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT, VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED) {
    VkBufferImageCopy copy{};
    copy.imageSubresource = {aspect, 0, 0, 1};
    copy.imageExtent = {extent.width, extent.height, 1};
    if (upload) context.Function<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage")(commands, buffer.Handle(), image.Handle(), layout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : layout, 1, &copy);
    else context.Function<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(commands, image.Handle(), layout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : layout, buffer.Handle(), 1, &copy);
}

Words picture(Random& random, VkExtent2D extent) {
    Words texels(static_cast<std::size_t>(extent.width) * extent.height);
    for (std::uint32_t y = 0; y < extent.height; ++y) {
        for (std::uint32_t x = 0; x < extent.width; ++x) {
            const auto noise = random.Next();
            const std::uint32_t ramp = x * 255u / extent.width | (y * 255u / extent.height) << 8u | ((x + y) & 0xffu) << 16u;
            const std::uint32_t edges = ((x / 9u + y / 5u) % 2u != 0u ? 0x00e6c828u : 0x0014283cu);
            const auto third = x * 3u / extent.width;
            texels[static_cast<std::size_t>(y) * extent.width + x] = 0xff000000u | (third == 0u ? noise & 0xffffffu : third == 1u ? ramp : edges);
        }
    }
    return texels;
}

void fsr1Upscaler(const Context& context) {
    struct Case {
        VkFormat window;
        std::uint32_t texelWords;
        VkExtent2D source;
        VkExtent2D output;
        float sharpness;
    };
    constexpr std::array<Case, 6> cases{{
        {VK_FORMAT_B8G8R8A8_UNORM, 1, {160, 90}, {320, 180}, 0.2f},
        {VK_FORMAT_R8G8B8A8_UNORM, 1, {161, 91}, {397, 203}, 0.0f},
        {VK_FORMAT_R8G8B8A8_UNORM, 1, {7, 5}, {9, 6}, 2.0f},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {160, 90}, {320, 180}, 0.2f},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {161, 91}, {397, 203}, 0.0f},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {3, 3}, {64, 64}, 1.0f},
    }};
    Random random(0xbb67ae85u);
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto& test = cases[index];
        const auto texels = picture(random, test.source);
        const auto words = static_cast<std::size_t>(test.output.width) * test.output.height * test.texelWords;
        const auto run = [&](const char* language) {
            select(language);
            AgcDriver::Fsr1Upscaler upscaler(context, test.window, test.sharpness);
            upscaler.Resize(test.source, test.output);
            Target source(context, VK_FORMAT_R8G8B8A8_UNORM, test.source, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            Target window(context, test.window, test.output, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            Buffer staging(context, texels.size() * 4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            Buffer readback(context, words * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            std::memcpy(staging.Bytes().data(), texels.data(), texels.size() * 4u);
            CommandBatch batch(context);
            transition(context, batch.Handle(), source.Handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            copyImage(context, batch.Handle(), staging, source, test.source, true);
            transition(context, batch.Handle(), source.Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            transition(context, batch.Handle(), window.Handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            upscaler.Record(batch.Handle(), source.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, window.Handle(), {0, 0});
            transition(context, batch.Handle(), window.Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            copyImage(context, batch.Handle(), readback, window, test.output, false);
            submit(context, batch);
            Words result(words);
            std::memcpy(result.data(), readback.Bytes().data(), words * 4u);
            return result;
        };
        const auto msl = run("msl");
        Require(std::adjacent_find(msl.begin(), msl.end(), std::not_equal_to<>()) != msl.end(), "the upscaled picture is one colour");
        const auto what = "FSR 1 upscaler case " + std::to_string(index);
        same(msl, run("spirv"), what + ", MSL against SPIR-V");
        matchesRecording(msl, what, laneOf(test.window));
    }
}

constexpr VkImageUsageFlags CopyUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

bool varied(const Words& words) {
    return std::adjacent_find(words.begin(), words.end(), std::not_equal_to<>()) != words.end();
}

Words record(const Context& context, VkFormat format, std::uint32_t texelWords, VkExtent2D extent, const std::function<void(VkCommandBuffer, VkImage)>& draw) {
    const auto words = static_cast<std::size_t>(extent.width) * extent.height * texelWords;
    Target target(context, format, extent, CopyUsage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    Buffer readback(context, words * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    CommandBatch batch(context);
    draw(batch.Handle(), target.Handle());
    copyImage(context, batch.Handle(), readback, target, extent, false);
    submit(context, batch);
    Words result(words);
    std::memcpy(result.data(), readback.Bytes().data(), words * 4u);
    return result;
}

void presentationPass(const Context& context) {
    constexpr std::uint64_t Bgra8 = 0x8000000000000000ull;
    constexpr std::uint64_t Rgba8 = 0x8000000022000000ull;
    constexpr std::uint64_t TenBit = 0x0100000000000000ull;
    constexpr std::uint64_t Rgb10Pq = 0x8100070422000000ull;
    constexpr std::uint64_t Bgr10Pq = 0x8100070400000000ull;
    constexpr auto Sdr = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    struct Case {
        std::uint64_t source;
        VkFormat format;
        std::uint32_t texelWords;
        VkColorSpaceKHR colorSpace;
        VkExtent2D size;
        VkExtent2D extent;
        float whiteNits;
    };
    constexpr std::array<Case, 14> cases{{
        {Bgra8, VK_FORMAT_B8G8R8A8_UNORM, 1, Sdr, {192, 108}, {192, 108}, 203.0f},
        {Rgba8, VK_FORMAT_R16G16B16A16_SFLOAT, 2, Sdr, {192, 108}, {331, 211}, 203.0f},
        {Bgra8, VK_FORMAT_R16G16B16A16_SFLOAT, 2, Sdr, {192, 108}, {75, 91}, 203.0f},
        {Bgra8, VK_FORMAT_B8G8R8A8_SRGB, 1, Sdr, {33, 17}, {200, 50}, 203.0f},
        {Bgra8 | TenBit, VK_FORMAT_B8G8R8A8_UNORM, 1, Sdr, {192, 108}, {192, 108}, 203.0f},
        {Rgba8 | TenBit, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 1, Sdr, {192, 108}, {192, 108}, 203.0f},
        {Bgra8 | TenBit, VK_FORMAT_R16G16B16A16_SFLOAT, 2, Sdr, {192, 108}, {331, 211}, 203.0f},
        {Rgb10Pq, VK_FORMAT_R16G16B16A16_SFLOAT, 2, Sdr, {192, 108}, {192, 108}, 1000.0f},
        {Bgr10Pq, VK_FORMAT_R16G16B16A16_SFLOAT, 2, Sdr, {192, 108}, {331, 211}, 1000.0f},
        {Rgb10Pq, VK_FORMAT_B8G8R8A8_UNORM, 1, Sdr, {192, 108}, {75, 91}, 100.0f},
        {Rgb10Pq, VK_FORMAT_R16G16B16A16_SFLOAT, 2, Sdr, {192, 108}, {192, 108}, 1.0f},
        {Rgb10Pq, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 1, VK_COLOR_SPACE_HDR10_ST2084_EXT, {192, 108}, {331, 211}, 1000.0f},
        {Bgr10Pq, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 1, Sdr, {192, 108}, {192, 108}, 4000.0f},
        {Rgba8, VK_FORMAT_R8G8B8A8_UNORM, 1, Sdr, {1, 1}, {5, 3}, 203.0f},
    }};
    Random random(0xa54ff53au);
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto& test = cases[index];
        auto texels = randomWords(random, static_cast<std::size_t>(test.size.width) * test.size.height);
        for (std::uint32_t code = 0; code < 1024u && code < texels.size() / 2u; ++code) texels[code] = code * 0x00100401u;
        for (const bool dump : {false, true}) {
            if (dump && test.colorSpace != Sdr) continue;
            const std::uint32_t stride = 1u + static_cast<std::uint32_t>(index) % 3u;
            const auto run = [&](const char* language) {
                select(language);
                AgcDriver::PresentationPass pass(context, 1);
                const auto bind = [&](VkCommandBuffer commands) {
                    pass.BindTexels(0, commands, std::as_bytes(std::span(texels)), test.size.width, test.size.height, test.source, test.whiteNits);
                };
                Words result;
                if (dump) {
                    const auto extent = AgcDriver::PresentationPass::DumpExtent(test.size.width, test.size.height, stride);
                    result.resize(static_cast<std::size_t>(extent.width) * extent.height);
                    Buffer readback(context, result.size() * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
                    CommandBatch batch(context);
                    bind(batch.Handle());
                    pass.RecordDump(batch.Handle(), 0, stride, readback.Handle());
                    submit(context, batch);
                    std::memcpy(result.data(), readback.Bytes().data(), result.size() * 4u);
                } else {
                    result = record(context, test.format, test.texelWords, test.extent, [&](VkCommandBuffer commands, VkImage target) {
                        bind(commands);
                        pass.RecordPresent(commands, 0, target, test.format, test.colorSpace, test.extent, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                    });
                }
                pass.Release(0);
                return result;
            };
            const auto msl = run("msl");
            const auto what = std::string(dump ? "presentation dump case " : "presentation case ") + std::to_string(index);
            Require(texels.size() == 1u || varied(msl), (what + " is one colour").c_str());
            same(msl, run("spirv"), what + ", MSL against SPIR-V");
            matchesRecording(msl, what, dump ? Lane::Byte : laneOf(test.format));
        }
    }
}

void presentationUpscaler(const Context& context) {
    struct Case {
        VkFormat format;
        std::uint32_t texelWords;
        VkExtent2D source;
        VkExtent2D extent;
        float sharpness;
    };
    constexpr std::array<Case, 6> cases{{
        {VK_FORMAT_B8G8R8A8_UNORM, 1, {160, 90}, {320, 180}, 0.2f},
        {VK_FORMAT_R8G8B8A8_UNORM, 1, {161, 91}, {397, 283}, 0.0f},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {160, 90}, {500, 190}, 0.2f},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {161, 91}, {397, 283}, 0.0f},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {7, 5}, {9, 8}, 2.0f},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {160, 90}, {160, 90}, 1.0f},
    }};
    Random random(0x510e527fu);
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto& test = cases[index];
        const auto stageExtent = AgcDriver::PresentationUpscaler::StageExtent(test.source.width, test.source.height, test.extent);
        const auto texels = picture(random, stageExtent);
        const auto run = [&](const char* language) {
            select(language);
            AgcDriver::PresentationUpscaler upscaler(context, 1, test.sharpness);
            Buffer staging(context, texels.size() * 4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            std::memcpy(staging.Bytes().data(), texels.data(), texels.size() * 4u);
            Target loaded(context, VK_FORMAT_R8G8B8A8_UNORM, stageExtent, CopyUsage);
            auto result = record(context, test.format, test.texelWords, test.extent, [&](VkCommandBuffer commands, VkImage target) {
                transition(context, commands, loaded.Handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                copyImage(context, commands, staging, loaded, stageExtent, true);
                transition(context, commands, loaded.Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                const auto stage = upscaler.Stage(0, test.format, stageExtent);
                upscaler.RecordStageTransferDestination(commands, 0);
                VkImageBlit blit{};
                blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                blit.srcOffsets[1] = blit.dstOffsets[1] = {static_cast<std::int32_t>(stageExtent.width), static_cast<std::int32_t>(stageExtent.height), 1};
                context.Function<PFN_vkCmdBlitImage>("vkCmdBlitImage")(commands, loaded.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, stage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
                upscaler.RecordStageWritten(commands, 0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
                upscaler.RecordPresent(commands, 0, test.source.width, test.source.height, target, test.extent, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            });
            upscaler.Release(0);
            return result;
        };
        const auto msl = run("msl");
        const auto what = "presentation upscaler case " + std::to_string(index);
        Require(varied(msl), (what + " is one colour").c_str());
        same(msl, run("spirv"), what + ", MSL against SPIR-V");
        matchesRecording(msl, what, laneOf(test.format));
    }
}

void frameGeneration(const Context& context) {
    struct Case {
        VkFormat format;
        std::uint32_t texelWords;
        VkExtent2D extent;
        std::int32_t moveX;
        std::int32_t moveY;
    };
    constexpr std::array<Case, 5> cases{{
        {VK_FORMAT_B8G8R8A8_UNORM, 1, {640, 360}, 12, 8},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {640, 360}, 12, 8},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {397, 283}, -37, 21},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {130, 70}, 3, -5},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 2, {64, 64}, 1, 0},
    }};
    Random random(0x9b05688cu);
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto& test = cases[index];
        const auto width = static_cast<std::int32_t>(test.extent.width);
        const auto height = static_cast<std::int32_t>(test.extent.height);
        std::array<Words, 2> frames{picture(random, test.extent), {}};
        frames[1] = frames[0];
        for (std::int32_t y = 0; y < height; ++y) {
            for (std::int32_t x = 0; x < width; ++x) {
                const auto fromX = std::clamp(x - test.moveX, 0, width - 1);
                const auto fromY = std::clamp(y - test.moveY, 0, height - 1);
                auto& texel = frames[1][static_cast<std::size_t>(y * width + x)];
                if (y < height * 3 / 4) texel = frames[0][static_cast<std::size_t>(fromY * width + fromX)];
                if (random.Next() % 31u == 0u) texel ^= random.Next() & 0x001f1f1fu;
            }
        }
        const auto run = [&](const char* language) {
            select(language);
            AgcDriver::FrameGenerator generator(context, test.format, test.extent);
            std::array<std::unique_ptr<Buffer>, 2> staging;
            std::array<std::unique_ptr<Target>, 2> loaded;
            std::array<std::unique_ptr<Target>, 2> presented;
            for (std::size_t frame = 0; frame < 2; ++frame) {
                staging[frame] = std::make_unique<Buffer>(context, frames[frame].size() * 4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
                std::memcpy(staging[frame]->Bytes().data(), frames[frame].data(), frames[frame].size() * 4u);
                loaded[frame] = std::make_unique<Target>(context, VK_FORMAT_R8G8B8A8_UNORM, test.extent, CopyUsage);
                presented[frame] = std::make_unique<Target>(context, test.format, test.extent, CopyUsage);
            }
            return record(context, test.format, test.texelWords, test.extent, [&](VkCommandBuffer commands, VkImage target) {
                for (std::size_t frame = 0; frame < 2; ++frame) {
                    transition(context, commands, loaded[frame]->Handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                    copyImage(context, commands, *staging[frame], *loaded[frame], test.extent, true);
                    transition(context, commands, loaded[frame]->Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                    transition(context, commands, presented[frame]->Handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                    VkImageBlit blit{};
                    blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                    blit.srcOffsets[1] = blit.dstOffsets[1] = {width, height, 1};
                    context.Function<PFN_vkCmdBlitImage>("vkCmdBlitImage")(commands, loaded[frame]->Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, presented[frame]->Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
                    transition(context, commands, presented[frame]->Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
                    generator.RecordCapture(commands, presented[frame]->Handle());
                }
                generator.RecordBetween(commands, target);
                transition(context, commands, target, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            });
        };
        const auto msl = run("msl");
        Require(varied(msl), "the generated frame is one colour");
        const auto what = "frame generation case " + std::to_string(index);
        same(msl, run("spirv"), what + ", MSL against SPIR-V");
        matchesRecording(msl, what, laneOf(test.format));
    }
}

void colorTransfer(const Context& context) {
    struct Case {
        VkExtent2D extent;
        ColorTileMode mode;
        std::uint32_t elementBytes;
        bool swapRedBlue;
        bool tenBit;
        std::optional<float> pqWhiteNits;
    };
    constexpr auto Tiled = ColorTileMode::RenderTarget;
    constexpr auto Linear = ColorTileMode::Linear;
    constexpr std::array<Case, 11> cases{{
        {{128, 128}, Tiled, 4, false, false, std::nullopt},
        {{397, 283}, Tiled, 4, true, false, std::nullopt},
        {{397, 283}, Tiled, 4, false, true, std::nullopt},
        {{397, 283}, Tiled, 4, true, true, std::nullopt},
        {{397, 283}, Tiled, 4, false, false, 1000.0f},
        {{397, 283}, Tiled, 4, true, false, 1000.0f},
        {{128, 128}, Tiled, 4, true, false, 1.0f},
        {{256, 65}, Linear, 4, true, false, std::nullopt},
        {{256, 65}, Linear, 4, false, false, 203.0f},
        {{397, 283}, Tiled, 8, false, false, std::nullopt},
        {{397, 283}, Tiled, 8, true, false, std::nullopt},
    }};
    Random random(0x1f83d9abu);
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto& test = cases[index];
        const ColorTargetLayout layout(test.extent.width, test.extent.height, test.mode, test.elementBytes);
        const auto tiledWords = static_cast<std::size_t>(layout.Bytes() / 4u);
        const auto linearWords = static_cast<std::size_t>(test.extent.width) * test.extent.height;
        const auto source = randomWords(random, tiledWords);
        const auto texels = randomWords(random, linearWords);
        const auto memory = std::unique_ptr<void, decltype(&std::free)>(std::aligned_alloc(65536u, (layout.Bytes() + 65535u) / 65536u * 65536u), &std::free);
        Require(memory != nullptr, "aligned_alloc failed");
        const auto address = reinterpret_cast<std::uintptr_t>(memory.get());
        for (const bool toTiled : {false, true}) {
            if (toTiled && test.elementBytes == 8u) continue;
            const auto run = [&](const char* language) {
                select(language);
                GpuColorTransfer transfer(context);
                std::memcpy(memory.get(), source.data(), tiledWords * 4u);
                transfer.Upload(address, test.extent.width, test.extent.height, test.mode, test.elementBytes);
                Buffer exchange(context, linearWords * 4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
                std::memcpy(exchange.Bytes().data(), texels.data(), linearWords * 4u);
                const VkBufferCopy copy{0, 0, linearWords * 4u};
                const VkMemoryBarrier all{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
                const auto barrier = context.Function<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier");
                const auto copyBuffer = context.Function<PFN_vkCmdCopyBuffer>("vkCmdCopyBuffer");
                CommandBatch batch(context);
                if (toTiled) {
                    copyBuffer(batch.Handle(), exchange.Handle(), transfer.LinearBuffer(), 1, &copy);
                    barrier(batch.Handle(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &all, 0, nullptr, 0, nullptr);
                    transfer.Tile(batch.Handle());
                } else {
                    transfer.Detile(batch.Handle(), test.swapRedBlue, test.tenBit, test.elementBytes == 8u, test.pqWhiteNits);
                    barrier(batch.Handle(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &all, 0, nullptr, 0, nullptr);
                    copyBuffer(batch.Handle(), transfer.LinearBuffer(), exchange.Handle(), 1, &copy);
                }
                submit(context, batch);
                if (toTiled) transfer.WriteBack(address);
                Words result(toTiled ? tiledWords : linearWords);
                std::memcpy(result.data(), toTiled ? memory.get() : exchange.Bytes().data(), result.size() * 4u);
                return result;
            };
            const auto msl = run("msl");
            Require(toTiled ? msl != source : varied(msl), "the color transfer changed nothing");
            const auto what = std::string(toTiled ? "color tiling case " : "color detiling case ") + std::to_string(index);
            same(msl, run("spirv"), what + ", MSL against SPIR-V");
            matchesRecording(msl, what, Lane::Byte);
        }
    }
}

class View {
public:
    View(const Context& context, VkImage image, VkFormat format, VkImageAspectFlags aspect, VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D) : context(context) {
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = image;
        info.viewType = type;
        info.format = format;
        info.subresourceRange = {aspect, 0, 1, 0, 1};
        Check(context.Function<PFN_vkCreateImageView>("vkCreateImageView")(context.device, &info, nullptr, &view), "vkCreateImageView");
    }
    ~View() { context.Function<PFN_vkDestroyImageView>("vkDestroyImageView")(context.device, view, nullptr); }
    View(const View&) = delete;
    View& operator=(const View&) = delete;
    VkImageView Handle() const { return view; }

private:
    const Context& context;
    VkImageView view = VK_NULL_HANDLE;
};

std::uint32_t convertedDepth(std::uint32_t value, std::uint32_t mode) {
    if (mode < 2u) {
        const auto depth = static_cast<float>(value & 0xffffu) * std::bit_cast<float>(0x37800080u);
        if (mode == 1u) return std::bit_cast<std::uint32_t>(depth);
        return static_cast<std::uint32_t>(std::nearbyint(static_cast<double>(depth) * 16777215.0));
    }
    if (mode == 2u) return static_cast<std::uint32_t>((std::uint64_t{value & 0xffffffu} * 131070u + 16777215u) / 33554430u);
    const auto depth = std::bit_cast<float>(value);
    if (std::isnan(depth) || depth <= 0.0f) return 0u;
    return static_cast<std::uint32_t>(std::nearbyint(std::min(static_cast<double>(depth), 1.0) * 65535.0));
}

void depthConvert(const Context& context) {
    struct Case {
        std::uint32_t width;
        std::uint32_t rows;
        std::uint32_t sourceOffset;
        std::uint32_t destinationOffset;
        std::uint32_t slack;
    };
    constexpr std::array<Case, 4> cases{{{256, 256, 0, 0, 0}, {1, 1, 4, 12, 0}, {67, 13, 20, 36, 2}, {130, 9, 8, 0, 1}}};
    constexpr std::array<std::uint32_t, 16> edges{0u, 0x80000000u, 1u, 0x7fffffu, 0x00800000u, 0x3f800000u, 0x3f7fffffu, 0x3f800001u, 0x40000000u, 0xbf800000u, 0x7f7fffffu, 0x37000080u, 0x37000081u, 0x3700007fu, 0x33000000u, 0x36ffffffu};
    Random random(0x9b05688cu);
    for (std::uint32_t mode = 0; mode < 4u; ++mode) {
        const bool toDepth = mode < 2u;
        for (std::size_t index = 0; index < cases.size() * 2u; ++index) {
            const auto& test = cases[index / 2u];
            const bool faulty = index % 2u != 0u;
            if (faulty && mode != 3u) continue;
            const auto pairs = (test.width + 1u) / 2u;
            const auto sourcePitch = (toDepth ? pairs : test.width) + test.slack;
            const auto destinationPitch = (toDepth ? test.width : pairs) + test.slack;
            auto source = randomWords(random, test.sourceOffset / 4u + static_cast<std::size_t>(sourcePitch) * test.rows + 2u);
            auto* texels = source.data() + test.sourceOffset / 4u;
            for (std::uint32_t row = 0; row < test.rows; ++row) {
                for (std::uint32_t x = 0; x < (toDepth ? pairs : test.width); ++x) {
                    auto& word = texels[static_cast<std::size_t>(row) * sourcePitch + x];
                    const auto at = row * test.width + x;
                    if (toDepth && test.width == 256u) word = (row * test.width + x * 2u) | ((row * test.width + x * 2u + 1u) << 16u);
                    if (mode == 2u && test.width == 256u) word = (word & 0xff000000u) | (static_cast<std::uint32_t>((std::uint64_t{at % 65535u} * 2u + 1u) * 16777215u / 131070u) + at / 256u % 2u);
                    if (mode != 3u) continue;
                    word = at % 3u == 0u && at / 3u < edges.size() ? edges[at / 3u] : std::bit_cast<std::uint32_t>(static_cast<float>((static_cast<double>(word >> 16u) + ((word & 1u) != 0u ? 0.5 : 0.0)) / 65535.0));
                }
            }
            if (faulty) texels[static_cast<std::size_t>(test.rows - 1u) * sourcePitch + test.width - 1u] = index % 4u == 1u ? 0x7f800000u : 0xffc00000u;
            const auto before = randomWords(random, test.destinationOffset / 4u + static_cast<std::size_t>(destinationPitch) * test.rows + 2u);
            const auto run = [&](const char* language) {
                select(language);
                Buffer input(context, source.size() * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                Buffer output(context, before.size() * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                std::memcpy(input.Bytes().data(), source.data(), source.size() * 4u);
                std::memcpy(output.Bytes().data(), before.data(), before.size() * 4u);
                TextureDetiler detiler(context);
                std::vector<std::function<void()>> checks;
                CommandBatch batch(context);
                detiler.BeginBatch();
                detiler.DispatchDepthConvert(batch.Handle(), input.Handle(), test.sourceOffset, output.Handle(), test.destinationOffset, test.width, test.rows, sourcePitch * 4u, destinationPitch * 4u, (mode & 1u) != 0u ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D24_UNORM_S8_UINT, toDepth, [&](std::function<void()> check) { checks.push_back(std::move(check)); });
                submit(context, batch);
                std::uint32_t faults = 0;
                for (const auto& check : checks) {
                    try {
                        check();
                    } catch (const std::runtime_error&) {
                        ++faults;
                    }
                }
                Words result(before.size());
                std::memcpy(result.data(), output.Bytes().data(), before.size() * 4u);
                result.push_back(faults);
                return result;
            };
            auto want = before;
            for (std::uint32_t row = 0; row < test.rows; ++row) {
                const auto* from = texels + static_cast<std::size_t>(row) * sourcePitch;
                auto* to = want.data() + test.destinationOffset / 4u + static_cast<std::size_t>(row) * destinationPitch;
                for (std::uint32_t x = 0; x < test.width; ++x) {
                    if (toDepth) {
                        to[x] = convertedDepth(from[x / 2u] >> (x % 2u * 16u), mode);
                        continue;
                    }
                    if (x % 2u == 0u) to[x / 2u] = 0u;
                    to[x / 2u] |= convertedDepth(from[x], mode) << (x % 2u * 16u);
                }
            }
            want.push_back(faulty ? 1u : 0u);
            const auto what = "depth conversion mode " + std::to_string(mode) + " case " + std::to_string(index);
            const auto msl = run("msl");
            same(msl, run("spirv"), what + ", MSL against SPIR-V");
            same(msl, want, what + ", MSL against the reference");
        }
    }
}

void depthToStorage(const Context& context) {
    constexpr VkExtent2D Extent{67, 45};
    constexpr std::size_t Texels = Extent.width * Extent.height;
    constexpr std::array<VkRect2D, 3> rects{{{{0, 0}, Extent}, {{5, 9}, {20, 17}}, {{63, 40}, {4, 5}}}};
    Random random(0x5be0cd19u);
    Words depths(Texels);
    for (auto& depth : depths) depth = std::bit_cast<std::uint32_t>(static_cast<float>(random.Next() >> 8u) / 16777215.0f);
    depths[0] = 0u;
    depths[1] = 0x3f800000u;
    for (std::size_t index = 0; index < rects.size(); ++index) {
        const auto& rect = rects[index];
        const auto run = [&](const char* language) {
            const PushProgram program(context, language, DEPTH_TO_STORAGE_MSL, DEPTH_TO_STORAGE_SPV, 16, {8, 8, 1}, {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE}});
            Target source(context, VK_FORMAT_D32_SFLOAT, Extent, CopyUsage | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
            Target target(context, VK_FORMAT_R32_UINT, Extent, CopyUsage | VK_IMAGE_USAGE_STORAGE_BIT);
            const View from(context, source.Handle(), VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT);
            const View to(context, target.Handle(), VK_FORMAT_R32_UINT, VK_IMAGE_ASPECT_COLOR_BIT);
            Buffer input(context, Texels * 4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            Buffer output(context, Texels * 4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            std::memcpy(input.Bytes().data(), depths.data(), Texels * 4u);
            std::memset(output.Bytes().data(), 0xcd, Texels * 4u);
            program.Bind(0, 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, from.Handle());
            program.Bind(0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, to.Handle());
            CommandBatch batch(context);
            const auto commands = batch.Handle();
            transition(context, commands, source.Handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_DEPTH_BIT);
            transition(context, commands, target.Handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
            copyImage(context, commands, input, source, Extent, true, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_GENERAL);
            copyImage(context, commands, output, target, Extent, true, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);
            transition(context, commands, source.Handle(), VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_DEPTH_BIT);
            transition(context, commands, target.Handle(), VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
            program.Record(commands, {static_cast<std::uint32_t>(rect.offset.x), static_cast<std::uint32_t>(rect.offset.y), rect.extent.width, rect.extent.height}, {(rect.extent.width + 7u) / 8u, (rect.extent.height + 7u) / 8u, 1u});
            transition(context, commands, target.Handle(), VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
            copyImage(context, commands, output, target, Extent, false, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);
            submit(context, batch);
            Words result(Texels);
            std::memcpy(result.data(), output.Bytes().data(), Texels * 4u);
            return result;
        };
        const auto what = "depth to storage case " + std::to_string(index);
        const auto msl = run("msl");
        same(msl, run("spirv"), what + ", MSL against SPIR-V");
        Words want(Texels, Sentinel);
        for (std::uint32_t y = 0; y < rect.extent.height; ++y) {
            for (std::uint32_t x = 0; x < rect.extent.width; ++x) {
                const auto at = (static_cast<std::size_t>(rect.offset.y) + y) * Extent.width + static_cast<std::size_t>(rect.offset.x) + x;
                want[at] = depths[at];
            }
        }
        same(msl, want, what + ", MSL against the reference");
    }
}

Words clearedDepth(const Context& context, const char* language, VkExtent2D extent, VkRect2D rect, float background, float depth) {
    select(language);
    const auto texels = static_cast<std::size_t>(extent.width) * extent.height;
    Target target(context, VK_FORMAT_D32_SFLOAT, extent, CopyUsage | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    const View view(context, target.Handle(), VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT);
    Buffer output(context, texels * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkAttachmentDescription attachment{};
    attachment.format = VK_FORMAT_D32_SFLOAT;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
    const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_GENERAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.pDepthStencilAttachment = &reference;
    VkRenderPassCreateInfo passInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    passInfo.attachmentCount = 1;
    passInfo.pAttachments = &attachment;
    passInfo.subpassCount = 1;
    passInfo.pSubpasses = &subpass;
    VkRenderPass pass = VK_NULL_HANDLE;
    Check(context.Function<PFN_vkCreateRenderPass>("vkCreateRenderPass")(context.device, &passInfo, nullptr, &pass), "vkCreateRenderPass");
    const auto attached = view.Handle();
    VkFramebufferCreateInfo frameInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    frameInfo.renderPass = pass;
    frameInfo.attachmentCount = 1;
    frameInfo.pAttachments = &attached;
    frameInfo.width = extent.width;
    frameInfo.height = extent.height;
    frameInfo.layers = 1;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    Check(context.Function<PFN_vkCreateFramebuffer>("vkCreateFramebuffer")(context.device, &frameInfo, nullptr, &framebuffer), "vkCreateFramebuffer");
    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &push;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    Check(context.Function<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout")(context.device, &layoutInfo, nullptr, &layout), "vkCreatePipelineLayout");
    const auto vertex = CreateInternalShader(context, PRESENTATION_PASS_VERT_MSL, {1, 1, 1}, PRESENTATION_PASS_VERT_SPV, "vkCreateShaderModule", false);
    const auto fragment = CreateInternalShader(context, HTILE_CLEAR_APPLY_MSL, {1, 1, 1}, HTILE_CLEAR_APPLY_SPV, "vkCreateShaderModule", false);
    const std::array<VkPipelineShaderStageCreateInfo, 2> stages{{
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex, "main", nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment, "main", nullptr}}};
    const VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    const VkViewport area{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1;
    viewport.pViewports = &area;
    viewport.scissorCount = 1;
    viewport.pScissors = &rect;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depthState{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depthState.depthTestEnable = VK_TRUE;
    depthState.depthWriteEnable = VK_TRUE;
    depthState.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = static_cast<std::uint32_t>(stages.size());
    info.pStages = stages.data();
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depthState;
    info.layout = layout;
    info.renderPass = pass;
    VkPipeline pipeline = VK_NULL_HANDLE;
    Check(context.Function<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines")(context.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "vkCreateGraphicsPipelines");
    {
        CommandBatch batch(context);
        const auto commands = batch.Handle();
        VkClearValue clear{};
        clear.depthStencil.depth = background;
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = pass;
        begin.framebuffer = framebuffer;
        begin.renderArea = {{0, 0}, extent};
        begin.clearValueCount = 1;
        begin.pClearValues = &clear;
        context.Function<PFN_vkCmdBeginRenderPass>("vkCmdBeginRenderPass")(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
        CommandState recording;
        recording.Begin(commands);
        recording.BindPipeline(context, pipeline, 0);
        context.Function<PFN_vkCmdPushConstants>("vkCmdPushConstants")(commands, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4, &depth);
        context.Function<PFN_vkCmdDraw>("vkCmdDraw")(commands, 3, 1, 0, 0);
        context.Function<PFN_vkCmdEndRenderPass>("vkCmdEndRenderPass")(commands);
        transition(context, commands, target.Handle(), VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
        copyImage(context, commands, output, target, extent, false, VK_IMAGE_ASPECT_DEPTH_BIT);
        submit(context, batch);
    }
    context.Function<PFN_vkDestroyPipeline>("vkDestroyPipeline")(context.device, pipeline, nullptr);
    context.Function<PFN_vkDestroyShaderModule>("vkDestroyShaderModule")(context.device, fragment, nullptr);
    context.Function<PFN_vkDestroyShaderModule>("vkDestroyShaderModule")(context.device, vertex, nullptr);
    context.Function<PFN_vkDestroyPipelineLayout>("vkDestroyPipelineLayout")(context.device, layout, nullptr);
    context.Function<PFN_vkDestroyFramebuffer>("vkDestroyFramebuffer")(context.device, framebuffer, nullptr);
    context.Function<PFN_vkDestroyRenderPass>("vkDestroyRenderPass")(context.device, pass, nullptr);
    Words result(texels);
    std::memcpy(result.data(), output.Bytes().data(), texels * 4u);
    return result;
}

void htileClear(const Context& context) {
    constexpr VkExtent2D Extent{67, 45};
    constexpr std::size_t Texels = Extent.width * Extent.height;
    constexpr VkRect2D Rect{{5, 9}, {40, 30}};
    constexpr std::array<float, 5> depths{0.0f, 1.0f, 0.5f, 0.1f, 0.33333334f};
    constexpr float Background = 0.75f;
    for (const auto depth : depths) {
        const auto what = "HTILE clear to " + std::to_string(depth);
        const auto msl = clearedDepth(context, "msl", Extent, Rect, Background, depth);
        same(msl, clearedDepth(context, "spirv", Extent, Rect, Background, depth), what + ", MSL against SPIR-V");
        Words want(Texels, std::bit_cast<std::uint32_t>(Background));
        for (std::uint32_t y = 0; y < Rect.extent.height; ++y) {
            for (std::uint32_t x = 0; x < Rect.extent.width; ++x) want[(static_cast<std::size_t>(Rect.offset.y) + y) * Extent.width + static_cast<std::size_t>(Rect.offset.x) + x] = std::bit_cast<std::uint32_t>(depth);
        }
        same(msl, want, what + ", MSL against the reference");
    }
}

void cmaskClear(const Context& context) {
    struct Case {
        VkFormat format;
        std::uint32_t elementBytes;
        VkExtent2D extent;
        std::uint32_t offsetWords;
        bool write;
        bool cleared;
    };
    constexpr std::array<Case, 8> cases{{
        {VK_FORMAT_R32_UINT, 4, {200, 120}, 0, true, true},
        {VK_FORMAT_R32G32_UINT, 8, {200, 120}, 5, true, true},
        {VK_FORMAT_R16_UINT, 2, {201, 77}, 3, true, true},
        {VK_FORMAT_R8_UINT, 1, {204, 77}, 1, true, true},
        {VK_FORMAT_R32_UINT, 4, {1100, 530}, 67, true, true},
        {VK_FORMAT_R32_UINT, 4, {200, 120}, 5, false, true},
        {VK_FORMAT_R32_UINT, 4, {200, 120}, 5, false, false},
        {VK_FORMAT_R32_UINT, 4, {1100, 530}, 0, false, true},
    }};
    constexpr std::array<std::uint32_t, 13> xMasks{0x008u, 0x000u, 0x040u, 0x000u, 0x080u, 0x000u, 0x100u, 0x000u, 0x200u, 0x008u, 0x010u, 0x040u, 0x020u};
    constexpr std::array<std::uint32_t, 13> yMasks{0x000u, 0x010u, 0x000u, 0x040u, 0x000u, 0x080u, 0x000u, 0x100u, 0x000u, 0x008u, 0x010u, 0x020u, 0x040u};
    constexpr std::array<std::uint32_t, 2> clearWords{0x81c2a3e4u, 0x15263748u};
    Random random(0xcbbb9d5du);
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto& test = cases[index];
        const auto blocksPerRow = (test.extent.width + 1023u) / 1024u;
        const auto cmaskWords = static_cast<std::size_t>(blocksPerRow) * ((test.extent.height + 511u) / 512u) * 1024u;
        auto cmask = randomWords(random, test.offsetWords + cmaskWords);
        for (auto& word : cmask) {
            for (std::uint32_t nibble = 0; nibble < 8u; ++nibble) {
                if (test.cleared && random.Next() % 3u == 0u) word &= ~(0xfu << (nibble * 4u));
                else word |= 1u << (nibble * 4u + random.Next() % 4u);
            }
        }
        const auto bytes = static_cast<std::size_t>(test.extent.width) * test.extent.height * test.elementBytes;
        const auto words = (bytes + 3u) / 4u;
        const auto before = randomWords(random, words);
        std::uint32_t codes = 0;
        const auto run = [&](const char* language) {
            select(language);
            Buffer metadata(context, cmask.size() * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            std::memcpy(metadata.Bytes().data(), cmask.data(), cmask.size() * 4u);
            Target target(context, test.format, test.extent, CopyUsage | VK_IMAGE_USAGE_STORAGE_BIT);
            const View view(context, target.Handle(), test.format, VK_IMAGE_ASPECT_COLOR_BIT);
            Buffer texels(context, words * 4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            std::memcpy(texels.Bytes().data(), before.data(), words * 4u);
            TextureDetiler detiler(context);
            CommandBatch batch(context);
            const auto commands = batch.Handle();
            detiler.BeginBatch();
            transition(context, commands, target.Handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
            copyImage(context, commands, texels, target, test.extent, true, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);
            detiler.DispatchCmaskClear(commands, metadata.Handle(), test.offsetWords * 4u, cmaskWords * 4u, view.Handle(), test.extent.width, test.extent.height, test.elementBytes, clearWords, test.write);
            copyImage(context, commands, texels, target, test.extent, false, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);
            submit(context, batch);
            codes = detiler.CmaskErrors();
            Words result(words + metadata.Bytes().size() / 4u);
            std::memcpy(result.data(), texels.Bytes().data(), words * 4u);
            std::memcpy(result.data() + words, metadata.Bytes().data(), metadata.Bytes().size());
            return result;
        };
        const auto what = "CMASK clear case " + std::to_string(index);
        const auto msl = run("msl");
        const auto mslCodes = codes;
        same(msl, run("spirv"), what + ", MSL against SPIR-V");
        Require(mslCodes == codes, (what + ": the error codes differ").c_str());
        auto want = before;
        std::uint32_t wantCodes = 0;
        std::uint32_t skipped = 0;
        for (std::uint32_t y = 0; y < test.extent.height; ++y) {
            for (std::uint32_t x = 0; x < test.extent.width; ++x) {
                std::uint32_t nibble = 0;
                for (std::uint32_t bit = 0; bit < 13u; ++bit) nibble |= static_cast<std::uint32_t>(std::popcount((x & ~7u & xMasks[bit]) ^ (y & ~7u & yMasks[bit])) & 1) << bit;
                nibble += (y / 512u * blocksPerRow + x / 1024u) * 8192u;
                if ((cmask[test.offsetWords + nibble / 8u] >> (nibble % 8u * 4u) & 0xfu) != 0u) {
                    ++skipped;
                    continue;
                }
                if (test.write) std::memcpy(reinterpret_cast<std::byte*>(want.data()) + (static_cast<std::size_t>(y) * test.extent.width + x) * test.elementBytes, clearWords.data(), test.elementBytes);
                else wantCodes = 1u;
            }
        }
        want.insert(want.end(), cmask.begin(), cmask.begin() + test.offsetWords);
        want.insert(want.end(), cmaskWords, 0xffffffffu);
        same(msl, want, what + ", MSL against the reference");
        Require(mslCodes == wantCodes, (what + ": the error codes are wrong").c_str());
        Require(skipped != 0u && wantCodes == (test.write || !test.cleared ? 0u : 1u), (what + " does not cover its branch").c_str());
    }
}
std::uint32_t differingBytes(std::uint32_t a, std::uint32_t b) {
    std::uint32_t mask = 0;
    for (std::uint32_t shift = 0; shift < 32u; shift += 8u) {
        if (((a ^ b) >> shift & 0xffu) != 0u) mask |= 0xffu << shift;
    }
    return mask;
}

void htileCheck(const Context& context) {
    struct Case {
        std::uint32_t offsetWords;
        std::uint32_t words;
        bool stencil;
        std::uint32_t kept;
        std::uint32_t common;
    };
    constexpr std::array<Case, 10> cases{{
        {0, 64, false, 0xffffffffu, 0u},
        {5, 1000, false, 0xfffffff0u, 0u},
        {5, 1000, false, 0xfffffff0u, 1u},
        {0, 1, false, 0xfffffff0u, 0u},
        {7, 1000, true, 0xfffffcf0u, 0u},
        {7, 1000, true, 0xfffffff0u, 0u},
        {7, 1000, true, 0xfffffcffu, 0u},
        {7, 1000, true, 0xffffffffu, 0u},
        {7, 129, true, 0xfffffcf0u, 1u},
        {64, 65, true, 0xfffffcf0u, 2u},
    }};
    Random random(0x3c6ef372u);
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto& test = cases[index];
        auto htile = randomWords(random, test.offsetWords + test.words + 3u);
        for (std::uint32_t i = 0; i < test.words; ++i) htile[test.offsetWords + i] &= test.kept;
        auto& last = htile[test.offsetWords + test.words - 1u];
        if (test.common == 1u) last |= 4u;
        if (test.common == 2u) last |= 0x200u;
        auto words = htile;
        words.insert(words.end(), 9, 0xffffffffu);
        const auto run = [&](const char* language) {
            select(language);
            Buffer metadata(context, htile.size() * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            Buffer check(context, 36, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            std::memcpy(metadata.Bytes().data(), htile.data(), htile.size() * 4u);
            std::memset(check.Bytes().data(), 0xff, 36);
            TextureDetiler detiler(context);
            CommandBatch batch(context);
            detiler.BeginBatch();
            detiler.DispatchHtileCheck(batch.Handle(), metadata.Handle(), test.offsetWords * 4u, test.words * 4u, test.stencil, check.Handle());
            submit(context, batch);
            Words result(words.size());
            std::memcpy(result.data(), metadata.Bytes().data(), htile.size() * 4u);
            std::memcpy(result.data() + htile.size(), check.Bytes().data(), 36);
            return result;
        };
        const auto what = "HTILE check case " + std::to_string(index);
        const auto msl = run("msl");
        same(msl, run("spirv"), what + ", MSL against SPIR-V");
        auto want = words;
        bool depth = true;
        bool stencil = test.stencil;
        for (std::uint32_t i = 0; i < test.words; ++i) {
            depth = depth && (htile[test.offsetWords + i] & 0xfu) == 0u;
            stencil = stencil && (htile[test.offsetWords + i] & 0x300u) == 0u;
        }
        for (std::uint32_t i = 0; i < test.words; ++i) {
            auto& word = want[test.offsetWords + i];
            if (!test.stencil && depth) word = 0xfffc000fu;
            if (test.stencil && depth) word = (word & 0x3f0u) | 0xfffff00fu;
            if (stencil) word |= 0x3f0u;
        }
        const std::array<std::uint32_t, 9> check{(depth ? 2u : 0u) | (stencil ? 4u : 0u), 3, depth ? 1u : 0u, 0, 0, 3, stencil ? 1u : 0u, 0, 0};
        std::copy(check.begin(), check.end(), want.end() - 9);
        same(msl, want, what + ", MSL against the reference");
    }
}

void stagingCopyBack(const Context& context) {
    constexpr std::uint32_t Counter = 0;
    constexpr std::uint32_t Result = 19;
    constexpr std::uint32_t Snapshot = 1040;
    constexpr std::uint32_t Target = 2055;
    constexpr std::uint32_t Total = 3072;
    const std::vector<std::vector<VkDescriptorType>> bindings{std::vector<VkDescriptorType>(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)};
    Random random(0x9e3779b9u);
    for (const bool bound : {false, true}) {
        const auto program = [&](const char* language) {
            if (bound) return std::make_unique<PushProgram>(context, language, STAGING_COPY_BACK_BOUND_MSL, STAGING_COPY_BACK_BOUND_SPV, 24, std::array<std::uint32_t, 3>{64, 1, 1}, bindings);
            return std::make_unique<PushProgram>(context, language, STAGING_COPY_BACK_MSL, STAGING_COPY_BACK_SPV, 40, std::array<std::uint32_t, 3>{64, 1, 1});
        };
        const auto metal = program("msl");
        const auto translated = program("spirv");
        Buffer memory(context, Total * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        if (bound) {
            for (const auto* each : {metal.get(), translated.get()}) {
                for (std::uint32_t binding = 0; binding < 4u; ++binding) each->Bind(0, binding, memory);
            }
        }
        std::uint32_t index = 0;
        for (const std::uint32_t count : {1u, 8u, 63u, 300u, 1000u}) {
            for (const bool always : {false, true}) {
                for (const bool counting : {false, true}) {
                    auto before = randomWords(random, Total);
                    before[Counter] = 7u;
                    for (std::uint32_t i = 0; i < count; ++i) {
                        const auto disturbed = [&](std::uint32_t odds) { return random.Next() % odds == 0u ? before[Snapshot + i] ^ (random.Next() & 0xffu) << 8u * (random.Next() % 4u) : before[Snapshot + i]; };
                        before[Result + i] = i / 8u % 3u == 1u ? before[Snapshot + i] : disturbed(3u);
                        before[Target + i] = disturbed(3u);
                    }
                    Words push;
                    if (bound) push = {Result, Snapshot, Target, count, always ? 1u : 0u, counting ? 1u : 0u};
                    else {
                        for (const auto at : {Result, Snapshot, Target, Counter}) {
                            const auto address = at == Counter && !counting ? 0u : memory.DeviceAddress() + at * 4u;
                            push.push_back(static_cast<std::uint32_t>(address));
                            push.push_back(static_cast<std::uint32_t>(address >> 32u));
                        }
                        push.push_back(count);
                        push.push_back(always ? 1u : 0u);
                    }
                    const std::array<std::uint32_t, 3> groups{(count + 63u) / 64u, 1, 1};
                    const auto what = std::string(bound ? "bound " : "") + "staging copy case " + std::to_string(index++);
                    const auto msl = metal->Run(memory, before, push, groups);
                    same(msl, translated->Run(memory, before, push, groups), what + ", MSL against SPIR-V");
                    auto want = before;
                    for (std::uint32_t line = 0; line < count; line += 8u) {
                        const auto end = std::min(line + 8u, count);
                        const bool written = always || !std::equal(before.begin() + Result + line, before.begin() + Result + end, before.begin() + Snapshot + line);
                        for (std::uint32_t i = line; written && i < end; ++i) {
                            const auto changed = differingBytes(before[Result + i], before[Snapshot + i]);
                            const auto kept = differingBytes(before[Target + i], before[Snapshot + i]);
                            const auto stored = always ? 0xffffffffu : changed & ~kept;
                            want[Target + i] = (before[Target + i] & ~stored) | (before[Result + i] & stored);
                            if (counting && (changed & kept) != 0u) ++want[Counter];
                        }
                    }
                    same(msl, want, what + ", MSL against the reference");
                }
            }
        }
    }
}

void storePageGather(const Context& context) {
    constexpr std::uint32_t WrittenCount = 3;
    constexpr std::uint32_t Overflow = 5;
    constexpr std::uint32_t Records = 16;
    constexpr std::uint32_t List = 1024;
    constexpr std::uint32_t Pages = 4096;
    constexpr std::uint64_t Base = 0x210040000ull;
    struct Case {
        std::uint32_t slots;
        std::uint32_t claims;
        std::uint32_t density;
    };
    constexpr std::array<Case, 5> cases{{{128, 1, 1}, {128, 7, 3}, {256, 70, 4}, {128, 0, 1}, {2, 7, 1}}};
    const PushProgram metal(context, "msl", STORE_PAGE_GATHER_MSL, STORE_PAGE_GATHER_SPV, 56, {256, 1, 1});
    const PushProgram translated(context, "spirv", STORE_PAGE_GATHER_MSL, STORE_PAGE_GATHER_SPV, 56, {256, 1, 1});
    Random random(0x6a09e667u);
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto& test = cases[index];
        const auto what = "store page gather case " + std::to_string(index);
        const std::uint32_t targets = Pages + test.slots * 1153u + 4u;
        const std::uint32_t source = targets + 32u;
        constexpr std::array<std::array<std::uint64_t, 2>, 3> spans{{{Base + 0x1010, Base + 0x9004}, {Base + 0x8800, Base + 0x15000}, {Base + 0x1fff8, Base + 0x2a00c}}};
        Buffer memory(context, (source + 0x10000u) * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        auto before = randomWords(random, source + 0x10000u);
        std::fill(before.begin() + Pages, before.begin() + Pages + test.slots, 0u);
        before[WrittenCount] = test.claims;
        before[Overflow] = 0;
        std::array<std::uint32_t, 3> starts{};
        for (std::uint32_t span = 0, at = source; span < spans.size(); ++span) {
            starts[span] = at;
            const auto address = memory.DeviceAddress() + at * 4u;
            const std::array<std::uint64_t, 4> target{spans[span][0], spans[span][1], address, 0};
            std::memcpy(before.data() + targets + span * 8u, target.data(), 32);
            at += static_cast<std::uint32_t>(spans[span][1] - spans[span][0]) / 4u;
        }
        std::map<std::uint32_t, Words> want;
        for (std::uint32_t claim = 0; claim < test.claims; ++claim) {
            const auto record = test.claims - 1u - claim;
            const auto chunk = (Base >> 17u) + claim % 3u;
            std::uint32_t mask = 0;
            for (std::uint32_t page = 0; page < 32u; ++page) mask |= random.Next() % test.density == 0u ? 1u << page : 0u;
            before[List + claim] = record;
            before[Records + 2u * record] = static_cast<std::uint32_t>(chunk) + 1u;
            before[Records + 2u * record + 1u] = mask;
            for (std::uint32_t page = 0; page < 32u; ++page) {
                const auto address = (chunk << 17u) + page * 4096u;
                const bool covered = std::any_of(spans.begin(), spans.end(), [&](const auto& span) { return address + 4096u > span[0] && address < span[1]; });
                if ((mask >> page & 1u) == 0u || !covered) continue;
                Words data(1024, 0xffffffffu);
                std::vector<bool> written(1024);
                for (std::uint32_t span = 0; span < spans.size(); ++span) {
                    for (std::uint32_t word = 0; word < 1024u; ++word) {
                        const auto at = address + word * 4u;
                        if (written[word] || at < spans[span][0] || at + 4u > spans[span][1]) continue;
                        data[word] = before[starts[span] + (at - spans[span][0]) / 4u];
                        written[word] = true;
                    }
                }
                want[static_cast<std::uint32_t>((address - Base) >> 12u) + 1u] = data;
            }
        }
        const auto data = Pages + test.slots * 129u;
        std::fill(before.begin() + data, before.begin() + data + test.slots * 1024u, 0xffffffffu);
        Words push;
        for (const std::uint64_t value : {memory.DeviceAddress(), memory.DeviceAddress() + Pages * 4u, memory.DeviceAddress() + targets * 4u, Base}) {
            push.push_back(static_cast<std::uint32_t>(value));
            push.push_back(static_cast<std::uint32_t>(value >> 32u));
        }
        for (const std::uint32_t value : {3u, test.slots, WrittenCount, Records, List, Overflow}) push.push_back(value);
        for (const auto* program : {&metal, &translated}) {
            const auto name = what + (program == &metal ? ", MSL" : ", SPIR-V");
            auto got = program->Run(memory, before, push, {64, 1, 1});
            std::map<std::uint32_t, Words> found;
            for (std::uint32_t slot = 0; slot < test.slots; ++slot) {
                const auto page = got.begin() + data + slot * 1024u;
                if (got[Pages + slot] != 0u) Require(found.emplace(got[Pages + slot], Words(page, page + 1024)).second, (name + " claimed a page twice").c_str());
                else Require(std::all_of(page, page + 1024, [](std::uint32_t word) { return word == 0xffffffffu; }), (name + " wrote an unclaimed page").c_str());
                std::copy(before.begin() + data + slot * 1024u, before.begin() + data + (slot + 1u) * 1024u, page);
                got[Pages + slot] = 0u;
            }
            const bool full = want.size() > test.slots;
            Require((got[Overflow] == 1u) == full, (name + ": the overflow word is wrong").c_str());
            got[Overflow] = 0u;
            same(got, before, name + ", other memory against the reference");
            Require(found.size() == (full ? test.slots : want.size()), (name + " claimed a wrong number of pages").c_str());
            for (const auto& [key, words] : found) {
                Require(want.contains(key), (name + " claimed a page that was not written").c_str());
                same(words, want[key], name + ", page " + std::to_string(key) + " against the reference");
            }
        }
    }
}

void splitSelect(const Context& context) {
    constexpr std::uint32_t TargetAt = 32;
    constexpr std::uint32_t ArgumentsAt = 200;
    struct Case {
        std::uint32_t lanes;
        std::uint32_t targets;
        std::uint32_t groups;
        std::uint32_t groupBase;
        std::uint32_t capacity;
        bool unknown;
    };
    constexpr std::array<Case, 6> cases{{{64, 5, 200, 0, 12800, false}, {32, 40, 150, 10, 4800, false}, {64, 64, 130, 100, 8000, false}, {64, 5, 200, 0, 12800, true}, {8, 1, 64, 0, 512, false}, {1, 33, 300, 7, 300, false}}};
    const std::vector<std::vector<VkDescriptorType>> bindings{{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER}};
    const PushProgram metal(context, "msl", SPLIT_SELECT_MSL, SPLIT_SELECT_SPV, 32, {64, 1, 1}, bindings);
    const PushProgram translated(context, "spirv", SPLIT_SELECT_MSL, SPLIT_SELECT_SPV, 32, {64, 1, 1}, bindings);
    Random random(0x5be0cd19u);
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto& test = cases[index];
        const auto listBase = TargetAt + 2u * test.capacity + 3u;
        const auto stateWords = listBase + (test.targets + 1u) * test.groups + 5u;
        constexpr std::uint32_t SelectWords = ArgumentsAt + 4u * 65u;
        auto before = randomWords(random, stateWords + SelectWords);
        auto* const words = before.data() + stateWords;
        before[2] = 5;
        before[3] = 7;
        before[4] = 5;
        words[0] = 0;
        std::fill(words + 132, words + ArgumentsAt, 0u);
        for (std::uint32_t lane = 0; lane < test.capacity; ++lane) {
            const auto target = random.Next() % (test.targets + 2u);
            const bool idle = target >= test.targets || lane / test.lanes % 5u == 4u;
            before[TargetAt + lane] = idle ? 0u : words[4u + 2u * target];
            before[TargetAt + test.capacity + lane] = idle ? 0u : words[5u + 2u * target];
        }
        if (test.unknown) before[TargetAt + 70] ^= 0x10000u;
        auto want = before;
        auto* const wantWords = want.data() + stateWords;
        for (std::uint32_t group = 0; group < test.groups && test.groupBase + group < 175u; ++group) {
            std::vector<bool> marked(test.targets + 1u);
            for (std::uint32_t lane = group * test.lanes; lane < std::min((group + 1u) * test.lanes, test.capacity); ++lane) {
                const auto low = before[TargetAt + lane];
                const auto high = before[TargetAt + test.capacity + lane];
                if (low == 0u && high == 0u) continue;
                std::uint32_t target = 0;
                while (target < test.targets && (words[4u + 2u * target] != low || words[5u + 2u * target] != high)) ++target;
                if (target == test.targets) wantWords[0] = 1u;
                marked[target] = true;
                marked[test.targets] = true;
            }
            for (std::uint32_t target = 0; target <= test.targets; ++target) {
                if (marked[target]) want[listBase + target * test.groups + wantWords[132u + target]++] = group;
            }
        }
        auto finished = want;
        auto* const finishedWords = finished.data() + stateWords;
        for (std::uint32_t target = 0; target <= test.targets; ++target) {
            finishedWords[ArgumentsAt + 4u * target] = wantWords[0] != 0u ? 0u : wantWords[132u + target];
            finishedWords[ArgumentsAt + 4u * target + 1u] = 1u;
            finishedWords[ArgumentsAt + 4u * target + 2u] = 1u;
            finishedWords[132u + target] = 0u;
        }
        finishedWords[1] += wantWords[0] != 0u ? 0u : 1u;
        finished[7] = finishedWords[1];
        for (const auto* program : {&metal, &translated}) {
            Buffer state(context, stateWords * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            Buffer selected(context, SelectWords * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            program->Bind(0, 0, state);
            program->Bind(1, 0, selected);
            const auto run = [&](const Words& from, std::uint32_t mode, std::uint32_t groups) {
                std::memcpy(state.Bytes().data(), from.data(), stateWords * 4u);
                std::memcpy(selected.Bytes().data(), from.data() + stateWords, SelectWords * 4u);
                CommandBatch batch(context);
                program->Record(batch.Handle(), {test.lanes, TargetAt, test.capacity, test.targets, listBase, test.groups, test.groupBase, mode}, {groups, 1, 1});
                submit(context, batch);
                Words result(from.size());
                std::memcpy(result.data(), state.Bytes().data(), stateWords * 4u);
                std::memcpy(result.data() + stateWords, selected.Bytes().data(), SelectWords * 4u);
                return result;
            };
            const auto what = "split selection case " + std::to_string(index) + (program == &metal ? ", MSL" : ", SPIR-V");
            auto got = run(before, 0, (test.groups + 63u) / 64u);
            for (std::uint32_t target = 0; target <= test.targets; ++target) {
                const auto list = got.begin() + listBase + target * test.groups;
                std::sort(list, list + std::min(got[stateWords + 132u + target], test.groups));
            }
            same(got, want, what + ", the lists against the reference");
            same(run(want, 1, 2), finished, what + ", the arguments against the reference");
        }
    }
}
std::uint32_t averagedField(const std::uint32_t* samples, std::uint32_t count, std::uint32_t offset, std::uint32_t mantissaBits) {
    std::uint64_t sum = 0;
    bool nan = false;
    bool infinity = false;
    const auto one = std::uint64_t{1} << mantissaBits;
    for (std::uint32_t sample = 0; sample < count; ++sample) {
        const auto field = samples[sample] >> offset & ((32u << mantissaBits) - 1u);
        const auto exponent = field >> mantissaBits;
        const auto mantissa = field % one;
        nan = nan || (exponent == 31u && mantissa != 0u);
        infinity = infinity || (exponent == 31u && mantissa == 0u);
        sum += exponent == 0u ? mantissa : (one + mantissa) << (exponent - 1u);
    }
    if (nan) return static_cast<std::uint32_t>(31u * one + one / 2u);
    if (infinity) return static_cast<std::uint32_t>(31u * one);
    sum /= count;
    std::uint32_t exponent = sum < one ? 0u : 1u;
    while (sum >= 2u * one) {
        sum /= 2u;
        ++exponent;
    }
    return static_cast<std::uint32_t>(exponent * one + sum % one);
}

void multisampleCopies(const Context& context) {
    struct Case {
        VkFormat element;
        VkFormat format;
        std::uint32_t bytes;
        bool packed;
    };
    constexpr std::array<Case, 10> cases{{
        {VK_FORMAT_R8_UINT, VK_FORMAT_R8_UINT, 1, false},
        {VK_FORMAT_R16_UINT, VK_FORMAT_R16_UINT, 2, false},
        {VK_FORMAT_R32_UINT, VK_FORMAT_R32_UINT, 4, false},
        {VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32_UINT, 8, false},
        {VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_R32G32B32A32_UINT, 16, false},
        {VK_FORMAT_R32_UINT, VK_FORMAT_R8G8B8A8_SINT, 4, false},
        {VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_R32G32B32A32_SINT, 16, false},
        {VK_FORMAT_R32_UINT, VK_FORMAT_R8G8B8A8_UNORM, 4, false},
        {VK_FORMAT_R32G32_UINT, VK_FORMAT_R16G16B16A16_UNORM, 8, false},
        {VK_FORMAT_R32_UINT, VK_FORMAT_R32_UINT, 4, true},
    }};
    constexpr VkExtent2D Extent{37, 21};
    constexpr std::uint32_t Pixels = Extent.width * Extent.height;
    Random random(0x1f83d9abu);
    for (const auto& test : cases) {
        for (const auto samples : {2u, 4u, 8u}) {
            const auto elements = Pixels * samples;
            const auto words = (std::size_t{elements} * test.bytes + 3u) / 4u;
            const auto resolvedWords = (std::size_t{Pixels} * test.bytes + 3u) / 4u;
            if ((context.limits.framebufferColorSampleCounts & samples) == 0) {
                std::printf("multisample copies at %u samples not tested, the device lacks them\n", samples);
                continue;
            }
            auto source = randomWords(random, words);
            if (elements * test.bytes % 4u != 0u) source.back() &= (1u << (elements * test.bytes % 4u * 8u)) - 1u;
            if (test.packed) {
                for (std::size_t word = 0; word < words; ++word) {
                    const auto kind = word / samples % 8u;
                    const auto spread = random.Next();
                    if (kind < 3u) source[word] &= ~(0x3e0u | 0x7c0u << 10u | 0x7c0u << 21u);
                    if (kind == 1u) source[word] = 0u;
                    if (kind == 2u) source[word] = 0x3dfu | 0x7bfu << 10u | 0x7bfu << 21u;
                    if (kind == 3u && word % samples == 0u) source[word] = 0x3e0u | 0x7c0u << 10u | 0x7c0u << 21u;
                    if (kind == 4u && word % samples == 1u) source[word] = 0x3e1u | 0x7c1u << 10u | 0x7c1u << 21u;
                    if (kind == 5u) source[word] = 1u << (spread % 10u) | 1u << (10u + spread / 16u % 11u) | 1u << (21u + spread / 256u % 11u);
                }
            }
            const auto run = [&](const char* language) {
                select(language);
                constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
                const Target image(context, test.format, Extent, usage, samples, VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT);
                const Target single(context, test.format, Extent, usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
                const View all(context, image.Handle(), test.element, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY);
                const View from(context, image.Handle(), test.format, VK_IMAGE_ASPECT_COLOR_BIT);
                const View to(context, single.Handle(), test.format, VK_IMAGE_ASPECT_COLOR_BIT);
                Buffer input(context, words * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                Buffer output(context, words * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                Buffer resolved(context, resolvedWords * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
                std::memcpy(input.Bytes().data(), source.data(), words * 4u);
                std::memset(output.Bytes().data(), 0, words * 4u);
                std::memset(resolved.Bytes().data(), 0, resolvedWords * 4u);
                std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
                TextureDetiler detiler(context);
                FirstSampleCopy copy(context, test.format, Extent, test.packed);
                CommandBatch batch(context);
                const auto commands = batch.Handle();
                detiler.BeginBatch();
                const auto upload = RecordMultisampleColorUpload(context, commands, image.Handle(), test.element, Extent, samples, test.bytes, input, 4096, nullptr);
                detiler.DispatchMultisampleReadback(commands, test.element, output.Handle(), 0, words * 4u, all.Handle(), Extent.width, Extent.height, 1, samples, 0, elements);
                const auto kept = copy.RecordInto(commands, nullptr, from.Handle(), VK_IMAGE_LAYOUT_GENERAL, to.Handle());
                transition(context, commands, single.Handle(), VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                copyImage(context, commands, resolved, single, Extent, false);
                submit(context, batch);
                Words result(words + resolvedWords);
                std::memcpy(result.data(), output.Bytes().data(), words * 4u);
                std::memcpy(result.data() + words, resolved.Bytes().data(), resolvedWords * 4u);
                return result;
            };
            auto want = source;
            want.resize(words + resolvedWords);
            auto* first = reinterpret_cast<std::byte*>(want.data() + words);
            for (std::uint32_t pixel = 0; pixel < Pixels; ++pixel) {
                const auto* texel = reinterpret_cast<const std::byte*>(source.data()) + std::size_t{pixel} * samples * test.bytes;
                if (!test.packed) {
                    std::memcpy(first + std::size_t{pixel} * test.bytes, texel, test.bytes);
                    continue;
                }
                const auto* fields = source.data() + std::size_t{pixel} * samples;
                want[words + pixel] = averagedField(fields, samples, 0, 5) | averagedField(fields, samples, 10, 6) << 10u | averagedField(fields, samples, 21, 6) << 21u;
            }
            const auto what = std::string(test.packed ? "packed average" : "multisample upload and first sample") + " of format " + std::to_string(static_cast<std::uint32_t>(test.format)) + " at " + std::to_string(samples) + " samples";
            const auto msl = run("msl");
            same(msl, run("spirv"), what + ", MSL against SPIR-V");
            same(msl, want, what + ", MSL against the reference");
        }
    }
}

Words detiled(const Context& context, TextureDetiler& detiler, TextureTileMode mode, std::uint32_t bytes, const TileMipLayout& mip, const DetileWindow& window, const Words& source) {
    constexpr std::uint32_t Slice = 5;
    constexpr std::size_t Offset = 28;
    constexpr VkImageUsageFlags usage = CopyUsage | VK_IMAGE_USAGE_STORAGE_BIT;
    const VkExtent2D extent{mip.width, mip.height};
    const auto format = TextureDetiler::ImageElementFormat(bytes);
    const auto words = [](std::uint64_t size) { return static_cast<std::size_t>(size + 3u) / 4u; };
    const auto tiledWords = words(mip.tiledSize) + Offset / 4u;
    const auto linearWords = words(mip.linearSize) + Offset / 4u;
    const auto pictureWords = words(std::uint64_t{mip.width} * mip.height * bytes);
    Require(source.size() >= std::max({tiledWords, linearWords, pictureWords}), "the detile source is too small");
    const auto filled = [&](std::size_t size, bool random) {
        auto buffer = std::make_unique<Buffer>(context, size * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        if (random) std::memcpy(buffer->Bytes().data(), source.data(), size * 4u);
        else std::memset(buffer->Bytes().data(), 0xcd, size * 4u);
        return buffer;
    };
    const auto tiled = filled(tiledWords, true);
    const auto linear = filled(linearWords, true);
    const auto picture = filled(pictureWords, true);
    const std::array<std::unique_ptr<Buffer>, 4> outputs{filled(linearWords, false), filled(tiledWords, false), filled(pictureWords, false), filled(tiledWords, false)};
    const Target detiledImage(context, format, extent, usage);
    const Target pictureImage(context, format, extent, usage);
    const View detiledView(context, detiledImage.Handle(), format, VK_IMAGE_ASPECT_COLOR_BIT);
    const View pictureView(context, pictureImage.Handle(), format, VK_IMAGE_ASPECT_COLOR_BIT);
    CommandBatch batch(context);
    const auto commands = batch.Handle();
    detiler.BeginBatch();
    for (const auto* image : {&detiledImage, &pictureImage}) {
        transition(context, commands, image->Handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
        copyImage(context, commands, *picture, *image, extent, true, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);
        transition(context, commands, image->Handle(), VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
    }
    const auto from = Offset + window.tiledBase;
    auto back = window;
    back.singleBlocks = false;
    detiler.Dispatch(commands, mode, bytes, tiled->Handle(), from, outputs[0]->Handle(), Offset, mip, false, Slice, false, window);
    detiler.Dispatch(commands, mode, bytes, linear->Handle(), Offset, outputs[1]->Handle(), from, mip, true, Slice, false, back);
    detiler.DispatchImage(commands, mode, bytes, tiled->Handle(), from, detiledView.Handle(), mip, false, Slice, window);
    detiler.DispatchImage(commands, mode, bytes, outputs[3]->Handle(), from, pictureView.Handle(), mip, true, Slice, back);
    transition(context, commands, detiledImage.Handle(), VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
    copyImage(context, commands, *outputs[2], detiledImage, extent, false, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);
    submit(context, batch);
    Words result;
    for (const auto& output : outputs) {
        const auto* data = reinterpret_cast<const std::uint32_t*>(output->Bytes().data());
        result.insert(result.end(), data, data + output->Bytes().size() / 4u);
    }
    return result;
}

void textureDetile(Context context, std::span<const TextureTileMode> modes) {
    using enum TextureTileMode;
    context.detileWordGroupsFaulty = false;
    constexpr std::array<std::uint32_t, 5> gcnFormats{1u, 7u, 20u, 62u, 75u};
    Random random(0x5be0cd19u);
    const auto source = randomWords(random, std::size_t{1} << 20u);
    select("msl");
    TextureDetiler msl(context);
    select("spirv");
    TextureDetiler spirv(context);
    for (const auto mode : modes) {
        Words all;
        const auto what = "detile mode " + std::to_string(static_cast<int>(mode));
        for (std::uint32_t bytes = 1; bytes <= 16u; bytes *= 2u) {
            const bool gcn = IsGcnTiled(mode);
            if (const auto equation = EquationSwizzleMode(mode); equation != 0u && FindTextureSwizzleEquation(equation, bytes) == nullptr) continue;
            std::vector<TileMipLayout> mips;
            std::uint32_t block = 0;
            if (gcn) {
                const auto geometry = GcnTiling(mode, bytes);
                block = geometry.blockBytes;
                mips = ComputeGcnMipLayout(mode, gcnFormats[std::countr_zero(bytes)], geometry.blockWidth * 2u, geometry.blockHeight * 2u, geometry.blockWidth * 2u, false, 1u);
            } else if (mode == kLinear) {
                block = 256;
                mips = ComputeElementMipLayout(mode, bytes, 93, 41, 1);
            } else {
                const auto shape = ThinBlockLayout(mode, bytes);
                block = shape[0];
                mips = ComputeElementMipLayout(mode, bytes, shape[1] + shape[1] / 2u + 3u, shape[2] + 5u, 4);
            }
            std::vector<TileMipLayout> levels{mips.front()};
            if (const auto tail = std::find_if(mips.begin(), mips.end(), [](const auto& mip) { return mip.tail; }); tail != mips.end()) levels.push_back(*tail);
            for (const auto& mip : levels) {
                std::vector<DetileWindow> windows(1);
                windows.front().pipeBankXor = !gcn && block > 256u ? 0x300u : 0u;
                const auto size = static_cast<std::uint32_t>(mip.tiledSize);
                DetileWindow part{};
                part.tiledBase = size / 4u / 256u * 256u;
                part.rangeBegin = part.tiledBase + 48u;
                part.rangeEnd = size - size / 8u / 16u * 16u;
                part.columnBegin = 3;
                part.rowBegin = 1;
                part.singleBlocks = true;
                if (part.rangeBegin < part.rangeEnd) windows.push_back(part);
                for (const auto& window : windows) {
                    const auto name = what + " at " + std::to_string(bytes) + " bytes, " + std::to_string(mip.width) + "x" + std::to_string(mip.height) + (window.singleBlocks ? ", part" : "");
                    select("msl");
                    const auto result = detiled(context, msl, mode, bytes, mip, window, source);
                    select("spirv");
                    same(result, detiled(context, spirv, mode, bytes, mip, window, source), name + ", MSL against SPIR-V");
                    all.insert(all.end(), result.begin(), result.end());
                }
            }
        }
        matchesRecording(all, what, Lane::Byte);
    }
}

}

int main(int argc, char** argv) {
    recordOutputs = argc == 2 && std::string_view(argv[1]) == "record";
    using enum TextureTileMode;
    constexpr std::array plainModes{kLinear, kStandard256B, kStandard4KB, kStandard64KB, kD256B, kD4KB, kD64KB};
    constexpr std::array xorModes{kZ64KBX, kS64KBX, kD64KBX, kR64KBX, kS64KBT, kD64KBT, kS4KBX, kD4KBX};
    constexpr std::array gcnModes{kGcnThin1D, kGcnDisplay2D, kGcnThin2D, kGcnDepth2D64, kGcnThin2DPrt};
    const std::array<std::pair<std::string_view, std::span<const TextureTileMode>>, 3> detileParts{{{"detile-plain", plainModes}, {"detile-xor", xorModes}, {"detile-gcn", gcnModes}}};
    const auto isPart = [&](const auto& part) { return argc == 2 && part.first == argv[1]; };
    const bool detileOnly = std::any_of(detileParts.begin(), detileParts.end(), isPart);
    try {
        auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        {
            auto context = AgcDriver::VulkanDeviceTestAccess::ContextOf(*device);
            if (!detileOnly) {
                bc1Decode(context);
                repack(context);
                dispatchArguments(context);
                meshArguments(context);
                sampleCounter(context);
                sampleDumps(context);
                performanceOverlay(context);
                fsr1Upscaler(context);
                presentationPass(context);
                presentationUpscaler(context);
                frameGeneration(context);
                colorTransfer(context);
                depthConvert(context);
                depthToStorage(context);
                htileClear(context);
                cmaskClear(context);
                htileCheck(context);
                stagingCopyBack(context);
                storePageGather(context);
                splitSelect(context);
                multisampleCopies(context);
            }
            for (const auto& part : detileParts) {
                if (recordOutputs || isPart(part)) textureDetile(context, part.second);
            }
            device->WaitIdle();
        }
        device.reset();
        std::puts("internal shader tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
