#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureDetiler.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureTiling.hpp"
#include "VulkanTestDevice.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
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
    Require(setenv("APS5_INTERNAL_SHADERS", language, 1) == 0, "setenv failed");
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

}

int main() {
    try {
        auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        {
            auto context = AgcDriver::VulkanDeviceTestAccess::ContextOf(*device);
            bc1Decode(context);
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
