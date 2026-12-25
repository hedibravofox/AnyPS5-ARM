#include "prx/libSceAgcDriver/Execution/include/MslReference.hpp"
#include "DepthFastClearHarness.hpp"
#include "Recompiler.hpp"
#include "ReferenceRuns.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ReferenceRuns::Directory;
using ReferenceRuns::Expect;
using ReferenceRuns::Run;
using AgcDriver::VulkanDevice;
using namespace AgcDriver::Metal;

constexpr std::uint32_t Threads = 32u;
constexpr std::uint32_t Groups = 64u;
constexpr std::size_t SurfaceBytes = 65536u;
alignas(256) std::array<std::uint32_t, Threads> Stored{};
alignas(256) std::array<std::uint32_t, Threads * Groups + 1u> Claimed{};
std::array<std::byte, SurfaceBytes * 2u> Pixels{};
constexpr std::uint32_t Samples = 4u;
std::array<std::byte, SurfaceBytes * 2u> SampledPixels{};
std::array<std::byte, SurfaceBytes * 2u> SampledDepth{};

alignas(256) constexpr std::array<std::uint32_t, 6> StoreCode{
    0x34020082u, 0x7e0402ffu, 0x12345678u, 0xe0701000u, 0x80000201u, 0xbf810000u
};

alignas(256) constexpr std::array<std::uint32_t, 6> WrongStoreCode{
    0x34020082u, 0x7e0402ffu, 0x12345679u, 0xe0701000u, 0x80000201u, 0xbf810000u
};

alignas(256) constexpr std::array<std::uint32_t, 9> ClaimCode{
    0x7e020281u, 0xe0c84000u, 0x80000100u, 0xbf8c0000u, 0x34040282u, 0x7e000204u, 0xe0701004u, 0x80000002u, 0xbf810000u
};

std::span<const std::byte> Bytes(std::span<const std::uint32_t> words) {
    return std::as_bytes(words);
}

void CheckHashes() {
    const std::array<std::uint32_t, 6> first{7u, 1u, 2u, 3u, 4u, 9u};
    const std::array<std::uint32_t, 6> swapped{7u, 3u, 4u, 1u, 2u, 9u};
    const std::array<std::uint32_t, 6> mixed{7u, 1u, 4u, 3u, 2u, 9u};
    const std::array<std::uint32_t, 6> header{8u, 1u, 2u, 3u, 4u, 9u};
    const std::vector<ReferenceRecords> pairs{{4u, 20u, 8u}};
    const auto expected = ReferenceHash(Bytes(first), pairs);
    Require(ReferenceHash(Bytes(first)) != ReferenceHash(Bytes(swapped)), "a hash in order does not see two swapped records");
    Require(expected == ReferenceHash(Bytes(swapped), pairs), "a hash of records in any order sees their order");
    Require(expected != ReferenceHash(Bytes(mixed), pairs), "a hash of records in any order misses words that changed their record");
    Require(expected != ReferenceHash(Bytes(header), pairs), "a hash of records in any order misses the word before them");
    Require(ReferenceHash(Bytes(first).first(23)) != ReferenceHash(Bytes(first)), "a hash misses the last byte");
    std::array<std::uint32_t, 67> longer{};
    for (std::uint32_t index = 0; index < longer.size(); ++index) longer[index] = index * 3u;
    const auto whole = ReferenceHash(Bytes(longer));
    for (std::size_t bit = 0; bit < longer.size() * 32u; ++bit) {
        longer[bit / 32u] ^= 1u << (bit % 32u);
        Require(ReferenceHash(Bytes(longer)) != whole, "a hash misses bit " + std::to_string(bit) + " of a long buffer");
        longer[bit / 32u] ^= 1u << (bit % 32u);
    }
    std::swap_ranges(longer.begin(), longer.begin() + 16, longer.begin() + 16);
    Require(ReferenceHash(Bytes(longer)) != whole, "a hash does not see two swapped parts of a long buffer");
    bool refused = false;
    try {
        static_cast<void>(ReferenceHash(Bytes(first), std::vector<ReferenceRecords>{{4u, 21u, 8u}}));
    } catch (const std::exception&) {
        refused = true;
    }
    Require(refused, "a range that holds no whole records was accepted");
}

std::vector<std::byte> Change(std::uint64_t begin, std::span<const std::byte> bytes) {
    const std::array<std::uint64_t, 2> range{begin, bytes.size()};
    const auto head = std::as_bytes(std::span(range));
    std::vector<std::byte> change(head.begin(), head.end());
    change.insert(change.end(), bytes.begin(), bytes.end());
    return change;
}

void CheckValues(const std::string& directory) {
    const std::array<std::uint32_t, 40> before{};
    std::array<std::uint32_t, 40> common{};
    for (std::uint32_t index = 0; index < common.size(); ++index) common[index] = 100u + index;
    auto rare = common;
    rare[5] = 1u;
    auto other = common;
    other[20] = 2u;
    auto both = rare;
    both[20] = 2u;
    auto unseen = common;
    unseen[5] = 3u;
    auto elsewhere = rare;
    elsewhere[30] = 1u;
    const auto check = [&](const std::string& path, std::span<const std::uint32_t> start, std::span<const std::uint32_t> metal) {
        ReferenceChecker checker(path, "test");
        const auto line = checker.Next(ReferenceKind::Draw);
        Require(line != nullptr, "the record has no draw 0");
        ReferenceRun run;
        run.kind = ReferenceKind::Draw;
        run.modules = {8u};
        run.before = Bytes(start);
        run.metal = Bytes(metal);
        run.targets.push_back({0u, metal.size_bytes()});
        const auto restore = checker.Restore(*line, run.targets);
        checker.Check(*line, run);
        return std::pair{checker.Summary(), restore};
    };
    const auto expect = [](const std::string& text, const std::string& part) { Require((text.find(part) != std::string::npos), "expected \"" + part + "\" in " + text); };
    auto kept = Change(0u, Bytes(rare).first(80));
    const auto rest = Change(80u, Bytes(rare).subspan(80));
    kept.insert(kept.end(), rest.begin(), rest.end());
    const auto path = [&](const std::string& name) { return directory + "/" + name; };
    ReferenceRuns::Entry entry{"varying", "0", {{sizeof(common), ReferenceRuns::Hex(ReferenceHash(Bytes(common))), "", kept.size()}}};
    const ReferenceWords words{{20u, {common[5], rare[5]}}, {80u, {common[20], other[20]}}};
    const auto write = [&](const std::string& name, bool listed) {
        ReferenceRuns::Write(path(name), "test", {{"draw 0", entry}}, kept);
        if (!listed) return;
        std::ofstream file(path(name), std::ios::app);
        file << "values draw 0 target 0 steady " << ReferenceRuns::Hex(ReferenceSteadyHash(Bytes(common), words)) << " words";
        for (const auto& [at, seen] : words) {
            file << ' ' << at;
            char separator = '=';
            for (const auto value : seen) file << std::exchange(separator, ',') << std::hex << value << std::dec;
        }
        file << '\n';
    };
    ReferenceRuns::Write(path("shape"), "test", {{"draw 0", {}}});
    ReferenceChecker shape(path("shape"), "test");
    {
        ReferenceRun run;
        run.kind = ReferenceKind::Draw;
        run.before = Bytes(before);
        run.metal = Bytes(common);
        run.targets.push_back({0u, sizeof(common)});
        const auto comparison = CompareReference(*shape.Next(ReferenceKind::Draw), run);
        Require(!comparison.equal && !comparison.sameTargets, "a run with a target that the record lacks counts as equal");
        const auto read = ReferenceRuns::Read({0, "[msl-reference] draw 0, modules : DIFFERENT: " + comparison.detail + '\n'}, "draw 0");
        Require(read.results.size() == 1u && read.results[0].bytes == sizeof(common) && read.results[0].hash == entry.results[0].hash, "the check does not say what the run wrote: " + comparison.detail);
        entry.before = read.before;
    }
    write("listed", true);
    const auto listed = path("listed");
    expect(check(listed, before, common).first, "1 equal");
    for (const auto& result : {rare, other, both}) {
        const auto text = check(listed, before, result).first;
        expect(text, "1 with values several SPIR-V runs gave");
        expect(text, "result: clean");
    }
    expect(check(listed, before, unseen).first, "result: fault, first at draw 0");
    expect(check(listed, before, elsewhere).first, "result: fault, first at draw 0");
    expect(check(listed, common, elsewhere).first, "1 from other memory");
    expect(check(listed, before, std::span(common).first(39)).first, "result: fault, first at draw 0");
    const auto restore = check(listed, before, common).second;
    auto restored = before;
    for (const auto& copy : restore.copies) std::memcpy(reinterpret_cast<std::byte*>(restored.data()) + copy.destination, restore.bytes.data() + copy.source, copy.bytes);
    Require(restored == rare, "the kept result is not the one the record holds");
    write("unlisted", false);
    expect(check(path("unlisted"), before, common).first, "1 equal");
    const auto unsettled = check(path("unlisted"), before, elsewhere).first;
    expect(unsettled, "1 without a list of their values");
    expect(unsettled, "result: incomplete");

    const auto refuses = [](const std::string& what, const auto& action) {
        bool refused = false;
        try {
            action();
        } catch (const std::exception&) {
            refused = true;
        }
        Require(refused, what + " was accepted");
    };
    const auto ranged = [&](std::uint64_t begin, std::uint64_t bytes) {
        const std::array<std::uint64_t, 2> range{begin, bytes};
        auto change = kept;
        std::ranges::copy(std::as_bytes(std::span(range)), change.begin() + 96);
        return change;
    };
    for (const auto& [name, bytes] : {std::pair{"cut off", std::vector(kept.begin(), kept.end() - 1)}, std::pair{"past the end of its target", ranged(84u, 80u)}, std::pair{"longer than its file", ranged(0u, 160u)}}) {
        ReferenceRuns::Write(path("kept"), "test", {{"draw 0", entry}}, bytes);
        refuses(std::string("a kept result that is ") + name, [&] { static_cast<void>(check(path("kept"), before, common)); });
    }
    std::ofstream(path("text")) << "draw 0\n";
    std::ofstream(path("text") + ".kept");
    refuses("another file", [&] { ReferenceChecker checker(path("text"), "test"); });
    refuses("a record of another set-up", [&] { ReferenceChecker checker(listed, "another"); });
}

void Dispatch(VulkanDevice& device, std::span<const std::uint32_t> code, std::span<std::uint32_t> output, std::uint32_t groups) {
    const auto address = reinterpret_cast<std::uintptr_t>(output.data());
    const std::array<std::uint32_t, 4> userData{static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), static_cast<std::uint32_t>(output.size_bytes()), 0x31016facu};
    const auto program = reinterpret_cast<std::uintptr_t>(code.data());
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{program, std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Threads, 1u, 1u}, 0u, {true, false, false}, false, 1u};
    ShaderRecompiler::RecompileRequest request{
        {ShaderRecompiler::ShaderStage::Compute, program, code, 0u, {}},
        {32u, 0u, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0u, 0u, 0u, 128u}
    };
    request.useCache = false;
    const auto result = ShaderRecompiler::Recompile(request);
    Require(!result.msl.empty(), "the program has no Metal text: " + result.mslRefusal);
    device.Dispatch(result, groups, 1u, 1u, {}, program);
    device.WaitIdle();
}

std::uintptr_t AlignedSurface(std::span<std::byte> storage) {
    void* pointer = storage.data();
    std::size_t space = storage.size();
    const auto surface = reinterpret_cast<std::uintptr_t>(std::align(SurfaceBytes, SurfaceBytes, pointer, space));
    Require(surface != 0u, "the draw's surface cannot be aligned");
    return surface;
}

void Draw(VulkanDevice& device, const DepthFastClearHarness::Shaders& compiled, std::uint32_t height) {
    using namespace DepthFastClearHarness;
    const auto surface = AlignedSurface(::Pixels);
    const std::array<AgcDriver::Graphics::CompiledShader, 2> shaders{{
        {ShaderStage::Vertex, &compiled.vertex, 0},
        {ShaderStage::Fragment, &compiled.pixel, PixelPushOffset(compiled.vertexPush, device.Target())}
    }};
    AgcDriver::Graphics::State state{};
    state.stages = {AgcDriver::Graphics::ShaderPath::Vertex, 0u, 32u, 32u, std::nullopt, std::nullopt};
    state.color = {surface, {Width, Height}, VK_FORMAT_R8G8B8A8_UNORM, SurfaceBytes, 0xe4u};
    state.color.surfaceAddress = state.color.address;
    state.color.surfaceExtent = state.color.extent;
    state.color.tileMode = AgcDriver::Graphics::ColorTileMode::RenderTarget;
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.renderExtent = {Width, Height};
    state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    state.viewport = {0, static_cast<float>(Height), static_cast<float>(Width), -static_cast<float>(Height), 0, 1};
    state.negativeOneToOne = false;
    state.scissor = {{0, 0}, {Width, height}};
    state.cullMode = VK_CULL_MODE_NONE;
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.colorWriteMask = 15;
    state.blends = {state.blend};
    device.Draw(state, {0, static_cast<std::uint32_t>(Triangles().size()), 0, 1, 0, false}, shaders);
    device.WaitIdle();
}

void DrawSamples(VulkanDevice& device, const DepthFastClearHarness::Shaders& compiled, std::uint16_t samples) {
    using namespace DepthFastClearHarness;
    const std::array<AgcDriver::Graphics::CompiledShader, 2> shaders{{
        {ShaderStage::Vertex, &compiled.vertex, 0},
        {ShaderStage::Fragment, &compiled.pixel, PixelPushOffset(compiled.vertexPush, device.Target())}
    }};
    AgcDriver::Graphics::State state{};
    state.stages = {AgcDriver::Graphics::ShaderPath::Vertex, 0u, 32u, 32u, std::nullopt, std::nullopt};
    state.color = {AlignedSurface(SampledPixels), {Width, Height}, VK_FORMAT_R16G16B16A16_SFLOAT, SurfaceBytes, 0xe4u};
    state.color.tileMode = AgcDriver::Graphics::ColorTileMode::RenderTarget;
    state.color.elementBytes = 8u;
    state.color.surfaceAddress = state.color.address;
    state.color.surfaceExtent = state.color.extent;
    state.color.samples = Samples;
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.depth = AgcDriver::Graphics::DepthTarget{AlignedSurface(SampledDepth), 0, {Width, Height}, VK_FORMAT_D32_SFLOAT, 1.0f, 0, 0, false, Samples};
    state.depthTest = true;
    state.depthWrite = true;
    state.depthCompare = VK_COMPARE_OP_LESS_OR_EQUAL;
    state.samples = Samples;
    state.quadSampleMask.fill(samples);
    state.renderExtent = {Width, Height};
    state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    state.viewport = {0, static_cast<float>(Height), static_cast<float>(Width), -static_cast<float>(Height), 0, 1};
    state.negativeOneToOne = false;
    state.scissor = {{0, 0}, {Width, Height}};
    state.cullMode = VK_CULL_MODE_NONE;
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.blendEnable = VK_TRUE;
    state.blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    state.blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    state.blend.colorBlendOp = VK_BLEND_OP_ADD;
    state.blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    state.blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    state.blend.alphaBlendOp = VK_BLEND_OP_ADD;
    state.blend.colorWriteMask = 15;
    state.blends = {state.blend};
    device.Draw(state, {0, static_cast<std::uint32_t>(Triangles().size()), 0, 1, 0, false}, shaders);
    device.WaitIdle();
}

std::array<std::uint32_t, Threads * Groups + 1u> KeptClaims() {
    std::array<std::uint32_t, Threads * Groups + 1u> claims{};
    claims[0] = Threads * Groups;
    for (std::uint32_t slot = 0; slot < Threads * Groups; ++slot) claims[slot + 1u] = Groups - 1u - slot / Threads;
    return claims;
}

int SampleChild(const std::string& mode, const std::string& path) {
    setenv("APS5_SYNC_DISPATCH", "1", 1);
    setenv("APS5_CHECK_REFERENCE", path.c_str(), 1);
    const auto device = OpenVulkanTestDevice();
    if (!device) return VulkanTestSkipped;
    const auto shaders = DepthFastClearHarness::Compile(*device);
    DrawSamples(*device, shaders, 0xffffu);
    DrawSamples(*device, shaders, mode == "samples-last" ? 0x7777u : 0xffffu);
    return 0;
}

int Child(const std::string& mode, const std::string& path) {
    if (mode.starts_with("samples-")) return SampleChild(mode, path);
    setenv("APS5_SYNC_DISPATCH", "1", 1);
    setenv("APS5_CHECK_REFERENCE", path.c_str(), 1);
    const auto device = OpenVulkanTestDevice();
    if (!device) return VulkanTestSkipped;
    Dispatch(*device, StoreCode, Stored, 1u);
    Require(std::ranges::all_of(Stored, [](std::uint32_t word) { return word == StoreCode[2]; }), "the store did not run");
    if (mode == "short") return 0;
    Dispatch(*device, mode == "wrong" ? WrongStoreCode : StoreCode, Stored, 1u);
    Dispatch(*device, ClaimCode, Claimed, Groups);
    if (mode != "learn") {
        Require(Claimed == KeptClaims(), "the dispatch did not leave the kept result in memory");
    } else {
        Require(Claimed[0] == Threads * Groups, "the claims did not run once: " + std::to_string(Claimed[0]));
        for (std::uint32_t group = 0; group < Groups; ++group) Require(std::count(Claimed.begin() + 1, Claimed.end(), group) == Threads, "group " + std::to_string(group) + " did not claim one slot per thread");
    }
    Dispatch(*device, mode == "later" ? WrongStoreCode : StoreCode, Claimed, 1u);
    Draw(*device, DepthFastClearHarness::Compile(*device), mode == "wrong-draw" ? DepthFastClearHarness::Height / 2u : DepthFastClearHarness::Height);
    return 0;
}

ReferenceRuns::Result& Target(ReferenceRuns::Entry& entry, std::span<const std::uint32_t> expected, const std::string& name) {
    const auto found = std::ranges::find(entry.results, expected.size_bytes(), &ReferenceRuns::Result::bytes);
    Require(found != entry.results.end(), "the check misses the written buffer of " + name);
    return *found;
}

void WriteRecord(const char* self, const std::string& path, const std::string& gpu) {
    ReferenceRuns::Entries entries;
    for (const auto* name : {"dispatch 0", "dispatch 1", "dispatch 2", "dispatch 3", "draw 0"}) entries[name] = {};
    ReferenceRuns::Write(path, gpu, entries);
    const auto first = Run(self, "learn", path);
    std::array<std::uint32_t, Threads> stored;
    stored.fill(StoreCode[2]);
    for (const auto* name : {"dispatch 0", "dispatch 1"}) {
        entries[name] = ReferenceRuns::Read(first, name);
        Require(Target(entries[name], stored, name).hash == ReferenceRuns::Hex(ReferenceHash(Bytes(stored))), std::string("the check took other bytes than ") + name + " wrote");
    }
    Require(entries["dispatch 0"].before != entries["dispatch 1"].before, "the second store does not start from the first one's result");
    auto claims = KeptClaims();
    auto& claim = entries["dispatch 2"] = ReferenceRuns::Read(first, "dispatch 2");
    claim.order = "reordered";
    const auto kept = Change(0u, Bytes(claims));
    auto& claimed = Target(claim, claims, "dispatch 2");
    claimed = {sizeof(claims), ReferenceRuns::Hex(ReferenceHash(Bytes(claims), std::vector<ReferenceRecords>{{4u, sizeof(claims), 4u}})), ":4-" + std::to_string(sizeof(claims)) + "-4", kept.size()};
    ReferenceRuns::Write(path, gpu, entries, kept);
    const auto second = Run(self, "check", path);
    Expect(second, "check: 3 equal, ");
    for (const auto* name : {"dispatch 3", "draw 0"}) entries[name] = ReferenceRuns::Read(second, name);
    std::fill_n(claims.begin(), Threads, StoreCode[2]);
    Require(Target(entries["dispatch 3"], claims, "dispatch 3").hash == ReferenceRuns::Hex(ReferenceHash(Bytes(claims))), "the store after the claims does not start from the kept result");
    Require(entries["draw 0"].results.size() == 1u && entries["draw 0"].results[0].bytes == std::uint64_t{DepthFastClearHarness::Width} * DepthFastClearHarness::Height * 4u, "the check took other targets than the draw's one color target");
    ReferenceRuns::Write(path, gpu, entries, kept);
}

void WriteSampleRecord(const char* self, const std::string& path, const std::string& gpu) {
    using namespace DepthFastClearHarness;
    ReferenceRuns::Entries entries;
    for (const auto* name : {"draw 0", "draw 1"}) entries[name] = {};
    ReferenceRuns::Write(path, gpu, entries);
    const auto learned = Run(self, "samples-learn", path);
    for (const auto* name : {"draw 0", "draw 1"}) {
        const auto& entry = entries[name] = ReferenceRuns::Read(learned, name);
        Require(entry.results.size() == 2u && entry.results[0].bytes == std::uint64_t{Width} * Height * Samples * 8u && entry.results[1].bytes == std::uint64_t{Width} * Height * Samples * 4u, std::string("the check does not take every sample of the color and depth targets of ") + name);
    }
    const auto& first = entries["draw 0"];
    const auto& second = entries["draw 1"];
    Require(first.before != second.before && first.results[0].hash != second.results[0].hash, "the second draw did not add to the first one's samples");
    Require(first.results[1].hash == second.results[1].hash, "the second draw changed the depth samples");
    ReferenceRuns::Write(path, gpu, entries);
}

}

int main(int argc, char** argv) {
    try {
        if (argc == 3) return Child(argv[1], argv[2]);
        CheckHashes();
        const Directory directory;
        CheckValues(directory.path);
        if (argc == 2 && std::string(argv[1]) == "--file") return 0;
        std::string gpu;
        {
            const auto device = OpenVulkanTestDevice();
            if (!device) return VulkanTestSkipped;
            gpu = device->DeviceName();
        }
        const auto path = directory.path + "/record";
        WriteRecord(argv[0], path, gpu);
        const auto unchanged = Run(argv[0], "check", path);
        Expect(unchanged, "check: 5 equal, ");
        Expect(unchanged, " 0 different, 0 after a difference, 0 from other memory, ");
        Expect(unchanged, " 0 no longer compared, 0 not in the record, 0 of the record not reached, ");
        Expect(unchanged, "result: clean");
        Expect(Run(argv[0], "wrong", path), "result: fault, first at dispatch 1");
        const auto later = Run(argv[0], "later", path);
        Expect(later, " 1 different, 0 after a difference, 0 from other memory, ");
        Expect(later, "result: fault, first at dispatch 3");
        Expect(Run(argv[0], "wrong-draw", path), "result: fault, first at draw 0");
        const auto shorter = Run(argv[0], "short", path);
        Expect(shorter, "check: 1 equal");
        Expect(shorter, " 4 of the record not reached, ");
        Expect(shorter, "result: incomplete");
        const auto samples = directory.path + "/samples";
        WriteSampleRecord(argv[0], samples, gpu);
        const auto same = Run(argv[0], "samples-check", samples);
        Expect(same, "check: 2 equal");
        Expect(same, "result: clean");
        Expect(Run(argv[0], "samples-last", samples), "result: fault, first at draw 1");
        std::puts("every checked dispatch and draw is compared with the record, and a kept result takes the place of the run's own");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
