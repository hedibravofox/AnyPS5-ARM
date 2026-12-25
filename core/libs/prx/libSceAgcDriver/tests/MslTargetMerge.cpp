#include "MslBackend/MslTargetMerge.hpp"
#include "MslText.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <stdexcept>
#include <string>

namespace {

using namespace ShaderRecompiler;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

ShaderPixelInputInfo PartialWrite() {
    ShaderPixelInputInfo pixel{};
    TargetMerge merge;
    merge.mask = 1u;
    merge.packing = ColorExportPacking::Unorm4_4_4_4;
    pixel.merges.push_back(merge);
    pixel.mergeSamples = 1u;
    return pixel;
}

bool Refused(const ShaderPixelInputInfo& pixel, bool depth = false, bool stencil = false, bool memory = false) {
    try {
        CheckMslTargetMerges(pixel, depth, stencil, memory, true);
        return false;
    } catch (const std::runtime_error&) {
        return true;
    }
}

void CheckOrder() {
    const std::array<MslMergeTexture, 2> slots{{{"4u", "texture2d<uint, access::read_write>"}, {"7u", "texture2d<uint, access::read_write>"}}};
    const auto text = MslMergeArguments({slots.begin(), slots.end()});
    const auto ordered = [](const std::string& body) { return CountText(body, "texture2d<") == 2u && CountText(body, ", raster_order_group(0)]];\n") == 2u; };
    RequireMslText(text, ReplaceText(text, ", raster_order_group(0)", ""), "a merged color target is not read and written in draw order in the Metal text", ordered);
}

void CheckRefusals() {
    const auto plain = PartialWrite();
    Require(!Refused(plain), "a merge without depth, stencil or coverage effects was refused");
    Require(Refused(plain, true) && Refused(plain, false, true), "a merge in a program that writes depth or stencil was accepted");
    struct Case {
        const char* name;
        std::function<void(ShaderPixelInputInfo&)> change;
    };
    const std::array<Case, 6> cases{{
        {"exports depth", [](auto& pixel) { pixel.psDepthExportEnable = true; }},
        {"exports a sample mask", [](auto& pixel) { pixel.psSampleMaskExportEnable = true; }},
        {"exports a stencil reference", [](auto& pixel) { pixel.psStencilRefExportEnable = true; }},
        {"uses alpha to coverage", [](auto& pixel) { pixel.psAlphaToCoverage = true; }},
        {"runs with a quad pixel mask", [](auto& pixel) { pixel.quadPixelMask = 0x3u; }},
        {"kills pixels under late tests of a draw writing depth", [](auto& pixel) { pixel.psPixelKillEnable = pixel.mergeDepthStencilWrites = true; }},
    }};
    for (const auto& entry : cases) {
        auto pixel = plain;
        entry.change(pixel);
        Require(Refused(pixel), std::string("a merge in a program that ") + entry.name + " was accepted");
    }
    auto early = plain;
    early.psPixelKillEnable = early.mergeDepthStencilWrites = early.psEarlyZ = true;
    Require(!Refused(early), "a merge in a program that kills pixels after early tests was refused");
    auto tested = plain;
    tested.mergeDepthStencilTests = true;
    Require(!Refused(tested) && Refused(tested, false, false, true), "only a merge in a program that writes memory under late tests may be refused");
    tested.psEarlyZ = true;
    Require(!Refused(tested, false, false, true), "a merge in a program that writes memory after early tests was refused");
}

}

int main() {
    try {
        CheckOrder();
        CheckRefusals();
        std::puts("Metal target merge tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
