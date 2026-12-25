#include "DeviceFeature.hpp"
#include "BdaAbi.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace ShaderRecompiler;

constexpr std::array<std::uint32_t, 21> Publication{
    0x34040082u, 0x7e020281u, 0xe0705000u, 0x80000102u, 0xbbfd0000u, 0xe0705100u, 0x80000102u,
    0xe0305200u, 0x80000302u, 0xbf8c3f70u, 0xe1c80000u, 0x00000000u, 0xe1c40000u, 0x00000000u,
    0xe0305300u, 0x80000402u, 0xbf8c3f70u, 0x4a060903u, 0xe0705400u, 0x80000302u, 0xbf810000u,
};
constexpr std::array<std::uint32_t, 7> PlainCopy{0x34040082u, 0xe0301000u, 0x80000302u, 0xbf8c3f70u, 0xe0701400u, 0x80000302u, 0xbf810000u};
constexpr std::array<std::uint32_t, 13> AcquireBetweenLoads{
    0x34040082u, 0xe0305000u, 0x80000302u, 0xbf8c3f70u, 0xe1c40000u, 0x00000000u,
    0xe0305004u, 0x80000402u, 0xbf8c3f70u, 0x4a060903u, 0xe0705400u, 0x80000302u, 0xbf810000u,
};
constexpr std::array<std::uint32_t, 13> PlainAfterInvalidation{
    0x34040082u, 0xe0305000u, 0x80000302u, 0xbf8c3f70u, 0xe1c40000u, 0x00000000u,
    0xe0301004u, 0x80000402u, 0xbf8c3f70u, 0x4a060903u, 0xe0701400u, 0x80000302u, 0xbf810000u,
};
constexpr std::array<std::uint32_t, 17> LdsLoads{
    0x34040082u, 0xd8d80040u, 0x03000002u, 0xd8e80001u, 0x04000002u, 0xd8f00002u, 0x05000002u, 0xdbfc0080u, 0x08000002u,
    0xbf8cc07fu, 0x4a060903u, 0x4a060b03u, 0x4a061103u, 0x4a061703u, 0xe0701000u, 0x80000302u, 0xbf810000u,
};
constexpr std::array<std::uint32_t, 7> BufferLoad{0x34040082u, 0xe0301000u, 0x80000302u, 0xbf8c3f70u, 0xd8340000u, 0x00000302u, 0xbf810000u};
constexpr std::array<std::uint32_t, 5> BufferAtomic{0x34040082u, 0x7e020281u, 0xe0c81000u, 0x80000102u, 0xbf810000u};
constexpr std::array<std::uint32_t, 7> GlobalLoad{0x34040082u, 0xdc308000u, 0x03000002u, 0xbf8c3f70u, 0xd8340000u, 0x00000302u, 0xbf810000u};
constexpr std::array<std::uint32_t, 7> LoadThenStore{0x34040082u, 0xdc308000u, 0x03000002u, 0xbf8c3f70u, 0xdc708000u, 0x00000302u, 0xbf810000u};
constexpr std::array<std::uint32_t, 8> LoadBarrierStore{0x34040082u, 0xdc308000u, 0x03000002u, 0xbf8c3f70u, 0xbf8a0000u, 0xdc708000u, 0x00000302u, 0xbf810000u};
constexpr std::array<std::uint32_t, 14> BranchOnRacingRead{0x34040082u, 0x7e020281u, 0x7e120501u, 0x7e060209u, 0xe0c81000u, 0x80000102u, 0xf4200200u, 0xfa000000u, 0xbf8cc07fu, 0xbf068008u, 0xbf850002u, 0xd8340000u, 0x00000302u, 0xbf810000u};
constexpr std::array<std::uint32_t, 12> BranchOnConstant{0x34040082u, 0x7e020281u, 0x7e120501u, 0x7e060209u, 0xf4200200u, 0xfa000000u, 0xbf8cc07fu, 0xbf068008u, 0xbf850002u, 0xd8340000u, 0x00000302u, 0xbf810000u};
constexpr std::array<std::uint32_t, 4> GlobalStore{0x34040082u, 0xdc708000u, 0x00000202u, 0xbf810000u};

void Check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

constexpr std::array<std::uint32_t, 4> Descriptor{0x1000u, 0u, 2048u, 0x31016facu};

RecompileResult Compile(std::span<const std::uint32_t> code, bool coherentBufferAtomics, std::span<const std::uint32_t> userData = Descriptor, std::uint32_t waveSize = 32u) {
    static constexpr std::array<std::uint32_t, 7> capabilities{
        ShaderRecompiler::DeviceFeature::Shader, ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::GroupNonUniform, ShaderRecompiler::DeviceFeature::PhysicalStorageBufferAddresses, ShaderRecompiler::DeviceFeature::StorageBuffer8BitAccess,
        ShaderRecompiler::DeviceFeature::GroupNonUniformBallot, ShaderRecompiler::DeviceFeature::GroupNonUniformShuffle,
    };
    static constexpr std::array<std::string_view, 3> extensions{"SPV_KHR_storage_buffer_storage_class", "SPV_KHR_physical_storage_buffer", "SPV_KHR_8bit_storage"};
    RecompileRequest request{};
    request.shader = {ShaderStage::Compute, 0x20000u, code, 0, {}};
    request.context.waveSize = waveSize;
    request.context.userData = userData;
    request.context.compute = ShaderComputeStageInfo{{64u, 1u, 1u}, 512u, {false, false, false}, false, 1u};
    request.target.vulkanVersion = 0x00403000u;
    request.target.spirvVersion = 0x00010600u;
    request.target.subgroupSize = 32;
    request.target.bdaAbiVersion = BdaAbi::Version;
    request.target.supportedCapabilities = capabilities;
    request.target.supportedExtensions = extensions;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024;
    request.target.maxWorkgroupSharedMemoryBytes = 49152;
    request.target.coherentBufferAtomics = coherentBufferAtomics;
    request.layout = {0, 0, 0, 128};
    request.useCache = false;
    return Recompile(request);
}

constexpr std::string_view DeviceFence = "atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);";

std::string AccessOrder(const std::string& text) {
    const std::array<std::pair<std::string_view, char>, 4> marks{{{"aps5_write_dword(", 'S'}, {"aps5_read_dword(", 'L'}, {DeviceFence, 'F'}, {"atomic_thread_fence(", 'x'}}};
    std::string order;
    for (std::size_t at = 0; at < text.size(); ++at) {
        for (const auto& [mark, letter] : marks) {
            if (text.compare(at, mark.size(), mark) != 0) continue;
            order += letter;
            break;
        }
    }
    order.erase(std::unique(order.begin(), order.end(), [](char left, char right) { return left == 'F' && right == 'F'; }), order.end());
    return order;
}

std::string MainText(std::span<const std::uint32_t> code, bool coherentBufferAtomics, const std::string& name) {
    return MslMain(MslSource(Compile(code, coherentBufferAtomics), name), name);
}

void CheckFences() {
    const auto ordered = [](std::string_view expected) {
        return [=](const std::string& text) { return AccessOrder(text) == expected; };
    };
    const auto flagged = MainText(Publication, true, "publication");
    const std::string message = "release and acquire are not device fences between the payload and the token: " + AccessOrder(flagged);
    RequireMslText(flagged, ReplaceText(flagged, DeviceFence, ""), message, ordered("SFSLFLS"));
    RequireMslText(flagged, ReplaceText(flagged, "thread_scope_device", "thread_scope_threadgroup"), message, ordered("SFSLFLS"));
    const auto unflagged = MainText(Publication, false, "publication");
    RequireMslText(unflagged, flagged, "a target without coherent buffer atomics got fences", ordered("SSLLS"));
    const auto acquire = MainText(AcquireBetweenLoads, true, "acquire");
    RequireMslText(acquire, ReplaceText(acquire, DeviceFence, ""), "buffer_gl0_inv does not keep two neighbouring coherent loads apart: " + AccessOrder(acquire), ordered("LFLS"));
}

void CheckGlobalLoadFences() {
    constexpr std::uint32_t Wait = 0xbf8c3f70u;
    constexpr std::array<std::uint32_t, 4> userData{0x10000u, 0u, 0u, 0u};
    const auto text = [&](std::initializer_list<std::uint32_t> between, bool flag, const std::string& name) {
        std::vector<std::uint32_t> code{0x7e040280u, 0xdc308000u, 0x00000002u};
        code.insert(code.end(), between);
        code.insert(code.end(), {0xdc308004u, 0x01000002u, Wait, 0x4a000300u, 0xdc708010u, 0x00000002u, 0xbf810000u});
        return MslMain(MslSource(Compile(code, flag, userData), name), name);
    };
    const auto order = [](const std::string& body) {
        std::string found;
        for (std::size_t at = 0; at < body.size(); ++at) {
            if (body.compare(at, 14u, "aps5_bda_read(") == 0) found += 'R';
            if (body.compare(at, 20u, "atomic_thread_fence(") == 0) found += body.compare(at, DeviceFence.size(), DeviceFence) == 0 ? 'F' : 'x';
        }
        return found;
    };
    const auto ordered = [&](std::string_view expected) { return [&order, expected](const std::string& body) { return order(body) == expected; }; };
    struct Between {
        const char* name;
        std::initializer_list<std::uint32_t> words;
        bool fences;
    };
    const std::array<Between, 6> cases{{
        {"nothing", {}, false},
        {"s_waitcnt", {Wait}, false},
        {"s_dcache_inv", {0xf4800000u, 0u}, false},
        {"s_waitcnt_vscnt", {0xbbfd0000u}, true},
        {"buffer_gl0_inv", {0xe1c40000u, 0u}, true},
        {"buffer_gl1_inv", {0xe1c80000u, 0u}, true},
    }};
    const auto fenced = text({0xbbfd0000u}, true, "s_waitcnt_vscnt");
    const auto joined = text({}, true, "nothing");
    for (const auto& entry : cases) {
        const std::string name = entry.name;
        const auto flagged = text(entry.words, true, name);
        if (entry.fences) {
            const auto message = name + " between two neighbouring global loads is not one device fence between two reads in the Metal text: " + order(flagged);
            RequireMslText(flagged, joined, message, ordered("RFR"));
            RequireMslText(flagged, ReplaceText(flagged, DeviceFence, ""), message, ordered("RFR"));
        } else {
            RequireMslText(flagged, fenced, name + " between two neighbouring global loads added a fence in the Metal text: " + order(flagged), ordered("RR"));
        }
        RequireMslText(text(entry.words, false, name), fenced, name + " added a fence on a target without coherent buffer atomics", ordered("RR"));
    }
}

void CheckCoherentPairs() {
    constexpr std::array<std::uint32_t, 7> pair{0x34040082u, 0xe0345000u, 0x80000302u, 0xbf8c3f70u, 0xe0745100u, 0x80000302u, 0xbf810000u};
    const auto source = MslSource(Compile(pair, true), "coherent dword pair");
    const auto text = MslMain(source, "coherent dword pair");
    const auto dwords = [](const std::string& body) {
        return CountText(body, "b.access = 2u;") == CountText(body, "b.access = ") && CountText(body, "b.access = ") != 0u && CountText(body, "aps5_read_dword(") == 2u && CountText(body, "aps5_write_dword(") == 2u && body.find("ulong") == std::string::npos;
    };
    RequireMslText(text, ReplaceText(text, "b.access = 2u;", "b.access = 0u;"), "a coherent dword pair does not use the dword atomics of the coherent accesses in the Metal text", dwords);
}

void CheckAccessModes() {
    const auto modes = [](std::string_view mode, std::size_t count) {
        return [=](const std::string& text) { return CountText(text, "b.access = " + std::string(mode)) == count && CountText(text, "b.access = ") == count; };
    };
    const auto coherent = MainText(Publication, true, "coherent accesses");
    RequireMslText(coherent, ReplaceText(coherent, "b.access = 2u;", "b.access = 1u;"), "glc buffer accesses are not atomic on a target with coherent buffer atomics", modes("2u;", 5));
    const auto ordered = MainText(Publication, false, "coherent accesses");
    RequireMslText(ordered, ReplaceText(ordered, "b.access = 1u;", "b.access = 0u;"), "glc buffer accesses are not coherent on a target without coherent buffer atomics", modes("1u;", 5));
    const auto plain = MainText(PlainCopy, true, "plain accesses");
    RequireMslText(plain, ReplaceText(plain, "b.access = 0u;", "b.access = 2u;"), "buffer accesses without glc or dlc became coherent", modes("0u;", 2));
    const auto counts = [](std::size_t none, std::size_t shared, std::size_t atomic) {
        return [=](const std::string& text) { return CountText(text, "b.access = 0u;") == none && CountText(text, "b.access = 1u;") == shared && CountText(text, "b.access = 2u;") == atomic; };
    };
    auto code = PlainAfterInvalidation;
    const auto invalidated = MainText(code, true, "invalidated accesses");
    RequireMslText(invalidated, ReplaceText(invalidated, "b.access = 1u;", "b.access = 0u;"), "plain buffer accesses beside buffer_gl0_inv and a glc access are not coherent", counts(0, 2, 1));
    code[4] = 0xf4800000u;
    code[5] = 0xfa000000u;
    const auto scalar = MainText(code, true, "scalar invalidation");
    RequireMslText(scalar, ReplaceText(scalar, "b.access = 1u;", "b.access = 0u;"), "plain buffer accesses beside s_dcache_inv and a glc access are not coherent", counts(0, 2, 1));
    code[4] = 0xbf800000u;
    code[5] = 0xbf800000u;
    const auto kept = MainText(code, true, "no invalidation");
    RequireMslText(kept, ReplaceText(kept, "b.access = 0u;", "b.access = 1u;"), "plain buffer accesses became coherent without a cache invalidation", counts(2, 0, 1));

    const auto source = MslSource(Compile(Publication, true), "coherent accesses");
    const auto function = [&](const std::string& name) {
        const auto begin = source.find(name + "(aps5_buffer b,");
        Check(begin != std::string::npos, "the Metal text has no " + name);
        return source.substr(begin, source.find("\n}\n", begin) - begin);
    };
    const auto load = function("aps5_load_word");
    RequireMslText(load, ReplaceText(load, "atomic_load_explicit", "plain_load"), "the atomic access mode does not load with an atomic", [](const std::string& body) {
        const auto mode = body.find("b.access == 2u");
        const auto atomic = body.find("atomic_load_explicit(");
        return mode != std::string::npos && atomic != std::string::npos && mode < atomic;
    });
    const auto store = function("aps5_write_dword");
    RequireMslText(store, ReplaceText(store, "atomic_store_explicit", "plain_store"), "the atomic access mode does not store with an atomic", [](const std::string& body) {
        const auto mode = body.find("b.access == 2u");
        const auto atomic = body.find("atomic_store_explicit(");
        return mode != std::string::npos && atomic != std::string::npos && mode < atomic;
    });
}

void CheckLdsBounds() {
    const auto text = MainText(LdsLoads, true, "LDS loads");
    const auto guarded = [](const std::string& body) {
        std::size_t loads = 0;
        for (auto at = body.find("= aps5_lds["); at != std::string::npos; at = body.find("= aps5_lds[", at + 1u)) {
            const auto index = body.substr(at + 11u, body.find(']', at) - at - 11u);
            const auto line = body.rfind('\n', at) + 1u;
            if (body.substr(line, at - line).find(index + " < 0x200u") == std::string::npos) return false;
            ++loads;
        }
        return loads == 7u && CountText(body, "threadgroup uint aps5_lds[512];") == 1u;
    };
    RequireMslText(text, ReplaceText(text, " < 0x200u", " < 0x201u"), "an LDS load is not limited to the 512 dwords of the array", guarded);
    RequireMslText(text, ReplaceText(text, "aps5_lds[512]", "aps5_lds[511]"), "the LDS array does not have the program's 512 dwords", guarded);
}

void CheckVectorSpans() {
    constexpr std::array<std::uint32_t, 16> userData{0u, 0u, 0u, 0u, 0x1000u, 0u, 16u, 0x31016facu, 0x2000u, 0u, 0u, 0u, 0x3000u, 0u, 1024u, 0x31016facu};
    for (const std::uint32_t components : {2u, 3u, 4u}) {
        for (const std::uint32_t waveSize : {32u, 64u}) {
            const auto name = "runtime buffer load x" + std::to_string(components) + " wave" + std::to_string(waveSize);
            const std::uint32_t opcode = components == 4u ? 2u : components == 3u ? 3u : 1u;
            const std::array<std::uint32_t, 13> code{
                0xe0340000u, 0x80010200u, 0xbf8c3f70u, 0x7e140502u, 0x7e160503u, 0x34280084u, 0x34020084u,
                0xe0301000u + (opcode << 18u), 0x80020401u, 0xbf8c3f70u, 0xe0701000u + (opcode << 18u), 0x80030414u, 0xbf810000u,
            };
            const auto source = MslSource(Compile(code, true, userData, waveSize), name);
            const auto text = MslMain(source, name);
            const std::string mask = components == 4u ? "0xfu" : components == 3u ? "0x7u" : "0x3u";
            const auto call = ", 0u, " + mask + ", ";
            const std::size_t loads = waveSize == 64u ? 2u : 1u;
            RequireMslText(text, ReplaceText(text, call, ", 0u, 1u, "), name + " is split into one span lookup per component", [&](const std::string& body) {
                std::size_t calls = 0;
                for (auto at = body.find("aps5_bda_read(aps5_b, "); at != std::string::npos; at = body.find("aps5_bda_read(aps5_b, ", at + 1u)) {
                    const auto line = body.substr(at, body.find('\n', at) - at);
                    if (line.find(call) != std::string::npos) ++calls;
                }
                return calls == loads;
            });
            const auto begin = source.find("uint4 aps5_bda_read(");
            Check(begin != std::string::npos, "the Metal text has no aps5_bda_read");
            const auto read = source.substr(begin, source.find("\n}\n", begin) - begin);
            RequireMslText(read, ReplaceText(read, "(last + 1u) * 4u - first * 4u", "4u"), "a vector load does not look up its whole span once", [](const std::string& body) {
                return CountText(body, "aps5_bda_lookup(") == 1u && CountText(body, "aps5_bda_lookup(b, firstAddress, (last + 1u) * 4u - first * 4u, ") == 1u && body.find("aps5_bda_lookup(") < body.find("for (");
            });
        }
    }
}

void CheckReportedStores() {
    struct Program {
        const char* name;
        std::span<const std::uint32_t> code;
        bool stores;
        bool addresses;
    };
    const std::array<Program, 5> programs{{
        {"a buffer load", BufferLoad, false, false},
        {"a buffer store", PlainCopy, true, false},
        {"a buffer atomic", BufferAtomic, true, false},
        {"a global load", GlobalLoad, false, false},
        {"a global store", GlobalStore, true, true},
    }};
    for (const auto& program : programs) {
        const auto result = Compile(program.code, true);
        (void)MslSource(result, program.name);
        const auto module = UnpackMslModuleWords(result.msl.Words());
        if (program.stores) Check(module.storesMemory, std::string(program.name) + " is not reported as storing memory");
        Check(result.facts.storesThroughAddresses == program.addresses, std::string(program.name) + (program.addresses ? " is not reported as storing through an address" : " is reported as storing through an address"));
        const bool faults = std::ranges::any_of(result.bindings, [](const DescriptorBinding& binding) { return binding.role == DescriptorRole::FaultBuffer; });
        Check(result.facts.faultReportOnly == (faults && !program.addresses), std::string(program.name) + " does not report whether it writes only faults to the fault buffer");
    }
}

void CheckVotes() {
    for (const std::uint32_t waveSize : {32u, 64u}) {
        const auto name = "wave" + std::to_string(waveSize);
        const auto text = [&](std::span<const std::uint32_t> code) { return MslMain(MslSource(Compile(code, true, Descriptor, waveSize), name), name); };
        Check(text(BranchOnRacingRead).find("simd_any(") != std::string::npos, name + ": lanes decide a scalar branch on their own read of memory the program writes");
        Check(text(BranchOnConstant).find("simd_any(") == std::string::npos, name + ": a branch on memory the program does not write takes a vote");
    }
}

void CheckStops() {
    constexpr std::string_view Leave = "if (aps5_stop) return;";
    constexpr std::string_view Barrier = "threadgroup_barrier(";
    const auto plain = MainText(LoadThenStore, true, "a load and a store");
    Check(plain.find(Leave) != std::string::npos, "a faulting invocation of a program without a barrier no longer leaves");
    const auto barrier = MainText(LoadBarrierStore, true, "a load, a barrier and a store");
    Check(barrier.find(Barrier) != std::string::npos, "the barrier is missing");
    Check(barrier.find(Leave) == std::string::npos, "a faulting invocation leaves before a barrier the others wait at");
    Check(barrier.find("aps5_faulted_h0 = aps5_faulted_h0 || aps5_stop;") != std::string::npos, "a faulting invocation does not mask its later writes");
}

}

int main() {
    try {
        CheckFences();
        CheckGlobalLoadFences();
        CheckCoherentPairs();
        CheckAccessModes();
        CheckLdsBounds();
        CheckVectorSpans();
        CheckReportedStores();
        CheckVotes();
        CheckStops();
        std::puts("Metal memory access tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
