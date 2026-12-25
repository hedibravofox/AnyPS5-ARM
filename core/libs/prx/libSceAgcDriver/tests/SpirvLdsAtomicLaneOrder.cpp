#include "DeviceFeature.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ShaderRecompiler;

constexpr std::uint32_t AddressZero = 0x7e020280u;
constexpr std::uint32_t DataOne = 0x7e040281u;
constexpr std::uint32_t WaitLds = 0xbf8cc07fu;
constexpr std::uint32_t EndProgram = 0xbf810000u;
constexpr std::uint32_t DsAddRtnU32 = 0xd8800000u;
constexpr std::uint32_t DsAddU32 = 0xd8000000u;
constexpr std::uint32_t DsMinRtnU32 = 0xd89c0000u;
constexpr std::uint32_t DsIncRtnU32 = 0xd88c0000u;
constexpr std::uint32_t ReturnOperands = 0x03000201u;
constexpr std::uint32_t PlainOperands = 0x00000201u;
constexpr std::uint32_t DsWriteB32 = 0xd8340000u;
constexpr std::uint32_t WriteReturn = 0x00000301u;
constexpr std::uint32_t DsAddRtnU64 = 0xd9800000u;
constexpr std::uint32_t WideOperands = 0x04000201u;
constexpr std::uint32_t DsWriteB64 = 0xd9340000u;
constexpr std::uint32_t WriteWideReturn = 0x00000401u;
constexpr std::uint32_t DsWrxchgRtnB32 = 0xd8b40000u;
constexpr std::uint32_t DsCmpstRtnB32 = 0xd8c00000u;
constexpr std::uint32_t CompareOperands = 0x03020201u;
constexpr std::uint32_t MoveExecLo = 0xbefe03ffu;
constexpr std::uint32_t MoveExecHi = 0xbeff03ffu;
constexpr std::uint32_t EvenLanes = 0x55555555u;
constexpr std::uint32_t HighPattern = 0x0f0f0f0fu;
constexpr std::uint32_t DeviceMemoryLdsDwords = 16384u;
constexpr std::uint32_t LowLanes = 0x7d880090u;
constexpr std::uint32_t SaveExec64 = 0xbe8a246au;
constexpr std::uint32_t SaveExec32 = 0xbe8a3c6au;
constexpr std::uint32_t RestoreExec64 = 0xbefe040au;
constexpr std::uint32_t RestoreExec32 = 0xbefe030au;
constexpr std::uint32_t SkipIfExecZero = 0xbf880005u;
constexpr std::uint32_t SkipIfSccZero = 0xbf840005u;
constexpr std::uint32_t SkipIfVccZero = 0xbf860005u;
constexpr std::uint32_t TripCount = 0x36080083u;
constexpr std::uint32_t CopyExec64 = 0xbe8a047eu;
constexpr std::uint32_t CopyExec32 = 0xbe8a037eu;
constexpr std::uint32_t CountDown = 0x4a0808c1u;
constexpr std::uint32_t TripsLeft = 0x7d020880u;
constexpr std::uint32_t DropDone64 = 0x87fe6a7eu;
constexpr std::uint32_t DropDone32 = 0x877e6a7eu;
constexpr std::uint32_t RepeatIfExecNonZero = 0xbf89fff7u;

struct Options {
    std::uint32_t waveSize = 64u;
    bool ordered = true;
    bool arithmetic = true;
    std::uint32_t subgroupSize = 32u;
    std::uint32_t threads = 256u;
    std::uint32_t ldsDwords = 64u;
    bool spanned = false;
    bool moltenVk = false;
};

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::string Compile(std::span<const std::uint32_t> body, const Options& options) {
    std::vector<std::uint32_t> capabilities{ShaderRecompiler::DeviceFeature::Shader, ShaderRecompiler::DeviceFeature::GroupNonUniform, ShaderRecompiler::DeviceFeature::GroupNonUniformBallot, ShaderRecompiler::DeviceFeature::GroupNonUniformShuffle, ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::PhysicalStorageBufferAddresses, ShaderRecompiler::DeviceFeature::StorageBuffer8BitAccess};
    if (options.arithmetic) capabilities.push_back(ShaderRecompiler::DeviceFeature::GroupNonUniformArithmetic);
    const std::array<std::uint32_t, 4> userData{};
    const std::array<std::string_view, 2> extensions{"SPV_KHR_physical_storage_buffer", "SPV_KHR_8bit_storage"};
    std::vector<std::uint32_t> code{AddressZero, DataOne};
    code.insert(code.end(), body.begin(), body.end());
    code.insert(code.end(), {WaitLds, EndProgram});
    RecompileRequest request{};
    request.shader = {ShaderStage::Compute, 0x20000u, code, 0, {}};
    request.context.waveSize = options.waveSize;
    request.context.userDataBaseRegister = 0;
    request.context.userData = userData;
    request.context.compute = ShaderComputeStageInfo{{options.threads, 1u, 1u}, options.ldsDwords, {false, false, false}, false, 1u};
    request.target.vulkanVersion = 0x00403000u;
    request.target.spirvVersion = 0x00010300u;
    request.target.subgroupSize = options.subgroupSize;
    request.target.bdaAbiVersion = 1;
    request.target.supportedCapabilities = capabilities;
    request.target.supportedExtensions = extensions;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024;
    request.target.maxWorkgroupSharedMemoryBytes = 49152;
    request.target.laneOrderedLdsAtomics = options.ordered;
    request.target.spannedWaves = options.spanned;
    request.target.waveLdsMemoryBarriers = options.moltenVk;
    request.target.ldsLockFences = options.moltenVk;
    request.layout = {0, 0, 0, 128};
    request.useCache = false;
    const auto result = Recompile(request);
    return MslSource(result, "LDS atomic");
}

std::string Compile(std::initializer_list<std::uint32_t> body, const Options& options) {
    return Compile(std::span<const std::uint32_t>(body.begin(), body.size()), options);
}

void CheckUnusedReturnIsUnchanged() {
    const auto used = Compile({DsAddRtnU32, ReturnOperands, WaitLds, DsWriteB32, WriteReturn}, {32u, true});
    const auto scans = [](std::size_t count) {
        return [=](const std::string& text) {
            const auto main = MslMain(text, "LDS atomic");
            return CountText(main, "atomic_fetch_add_explicit(") == 1u && CountText(main, "simd_prefix_exclusive_sum(") == count;
        };
    };
    for (const std::uint32_t waveSize : {32u, 64u}) {
        const auto name = "wave" + std::to_string(waveSize) + " ds_add_u32";
        const auto plain = Compile({DsAddU32, PlainOperands}, {waveSize, false});
        const auto unused = Compile({DsAddU32, PlainOperands}, {waveSize, true});
        RequireMslText(unused, used, "lane order changes the Metal text of a " + name + " whose result is unused", [&](const std::string& text) { return text == plain && scans(0u)(text); });
    }
    RequireMslText(used, Compile({DsAddRtnU32, ReturnOperands, WaitLds, DsWriteB32, WriteReturn}, {32u, false}), "a lane-ordered wave32 ds_add_rtn_u32 does not scan once and add once in the Metal text", scans(1u));
}

void CheckLockedProgramsAreUnchanged() {
    const auto unordered = Compile({DsAddRtnU64, WideOperands, WaitLds, DsWriteB64, WriteWideReturn, DsAddRtnU32, ReturnOperands, WaitLds, DsWriteB32, WriteReturn}, {64u, false});
    const auto ordered = Compile({DsAddRtnU64, WideOperands, WaitLds, DsWriteB64, WriteWideReturn, DsAddRtnU32, ReturnOperands, WaitLds, DsWriteB32, WriteReturn}, {64u, true});
    Require(ordered == unordered, "lane order changes the Metal text of a program whose LDS atomics already take the 64-bit workgroup lock");
}

std::vector<std::uint32_t> DivergentBody(const std::string& kind, std::uint32_t waveSize) {
    const bool wave64 = waveSize == 64u;
    const auto restore = wave64 ? RestoreExec64 : RestoreExec32;
    if (kind == "loop") return {TripCount, wave64 ? CopyExec64 : CopyExec32, DsWrxchgRtnB32, ReturnOperands, WaitLds, DsWriteB32, WriteReturn, CountDown, TripsLeft, wave64 ? DropDone64 : DropDone32, RepeatIfExecNonZero, restore};
    const auto skip = kind == "s_cbranch_execz" ? SkipIfExecZero : kind == "s_cbranch_scc0" ? SkipIfSccZero : SkipIfVccZero;
    return {LowLanes, wave64 ? SaveExec64 : SaveExec32, skip, DsWrxchgRtnB32, ReturnOperands, WaitLds, DsWriteB32, WriteReturn, restore};
}

void CheckWave64MetalText() {
    const auto count = [](const std::string& text, const std::string& part) { return CountText(MslMain(text, "LDS atomic"), part); };
    for (const std::uint32_t threads : {64u, 128u, 256u}) {
        for (const bool spanned : {false, true}) {
            Options options;
            options.moltenVk = true;
            options.threads = threads;
            options.spanned = spanned;
            const auto label = "a lane-ordered wave64 atomic, " + std::to_string(threads) + " threads" + (spanned ? ", spanned" : "");
            const auto add = Compile({DsAddRtnU32, ReturnOperands, WaitLds, DsWriteB32, WriteReturn}, options);
            Require(count(add, "atomic_fetch_add_explicit(") == 1u && count(add, "simd_prefix_exclusive_sum(") == 2u, label + ": ds_add_rtn_u32 does not add once for both halves in the Metal text");
            const auto swap = Compile({DsWrxchgRtnB32, ReturnOperands, WaitLds, DsWriteB32, WriteReturn}, options);
            Require(count(swap, "simd_any(") != 0u, label + ": ds_wrxchg_rtn_b32 has no lane rounds in the Metal text");
            options.ordered = false;
            const auto plain = Compile({DsAddRtnU32, ReturnOperands, WaitLds, DsWriteB32, WriteReturn}, options);
            Require(count(plain, "simd_any(") == 0u, label + ": an unordered ds_add_rtn_u32 has lane rounds in the Metal text");
        }
    }
}

bool MetalRoundsEndWith(const std::string& source, const std::string& barrier, const std::string& atomic, std::size_t atomics) {
    const auto text = MslMain(source, "LDS atomic");
    std::size_t found = 0;
    for (auto at = text.find("while (simd_any("); at != std::string::npos; at = text.find("while (simd_any(", at + 1u)) {
        const auto line = text.rfind('\n', at) + 1u;
        const std::string indent(at - line, ' ');
        const auto end = text.find("\n" + indent + "}\n", at);
        if (end == std::string::npos) return false;
        const auto body = text.substr(at, end + 1u - at);
        const auto count = CountText(body, atomic);
        if (count == 0u) continue;
        if (!body.ends_with("\n" + indent + "    " + barrier + "\n") || CountText(body, "_barrier(") != 1u) return false;
        found += count;
    }
    return found == atomics && CountText(text, atomic) == atomics;
}

void RequireMetalRounds(const std::vector<std::uint32_t>& body, const Options& options, bool wholeGroup, const std::string& label) {
    const auto usage = Compile(body, options);
    const auto barrier = std::string(wholeGroup ? "threadgroup" : "simdgroup") + "_barrier(mem_flags::" + (options.ldsDwords == DeviceMemoryLdsDwords ? "mem_device" : "mem_threadgroup") + ");";
    const auto other = std::string(wholeGroup ? "simdgroup" : "threadgroup") + barrier.substr(barrier.find("_barrier("));
    const auto accepts = [&](const std::string& text) { return MetalRoundsEndWith(text, barrier, "atomic_exchange_explicit(", options.waveSize == 64u ? 2u : 1u); };
    const auto message = label + ": a lane round of the Metal text does not end with one " + barrier + " outside the leader's branch";
    RequireMslText(usage, ReplaceText(usage, barrier, ""), message, accepts);
    RequireMslText(usage, ReplaceText(usage, barrier, other), message, accepts);
    RequireMslText(usage, ReplaceText(usage, barrier, "if (aps5_lane == 0u) " + barrier), message, accepts);
}

void CheckMetalRoundsAreOrdered() {
    for (const std::uint32_t waveSize : {32u, 64u}) {
        for (const std::uint32_t threads : {32u, 64u, 256u}) {
            for (const std::uint32_t ldsDwords : {64u, DeviceMemoryLdsDwords}) {
                Options options;
                options.moltenVk = true;
                options.waveSize = waveSize;
                options.threads = threads;
                options.ldsDwords = ldsDwords;
                const auto shape = ", wave" + std::to_string(waveSize) + ", " + std::to_string(threads) + " threads, " + std::to_string(ldsDwords) + " LDS dwords";
                std::vector<std::uint32_t> masked{MoveExecLo, EvenLanes};
                if (waveSize == 64u) masked.insert(masked.end(), {MoveExecHi, HighPattern});
                masked.insert(masked.end(), {DsWrxchgRtnB32, ReturnOperands, WaitLds, DsWriteB32, WriteReturn});
                RequireMetalRounds(masked, options, threads <= waveSize, "masked ds_wrxchg_rtn_b32" + shape);
                for (const std::string kind : {"s_cbranch_execz", "s_cbranch_scc0", "s_cbranch_vccz", "loop"}) RequireMetalRounds(DivergentBody(kind, waveSize), options, threads <= waveSize, "ds_wrxchg_rtn_b32 under " + kind + shape);
            }
        }
    }
}

void CheckMetalTextWithoutArithmetic() {
    constexpr std::array<std::uint32_t, 16> opcodes{0x20u, 0x21u, 0x22u, 0x23u, 0x24u, 0x25u, 0x26u, 0x27u, 0x28u, 0x29u, 0x2au, 0x2bu, 0x2cu, 0x2du, 0x30u, 0x34u};
    for (const std::uint32_t opcode : opcodes) {
        for (const std::uint32_t waveSize : {32u, 64u}) {
            for (const std::uint32_t threads : {32u, 64u, 128u, 256u}) {
                for (const std::uint32_t ldsDwords : {64u, DeviceMemoryLdsDwords}) {
                    for (const bool masked : {false, true}) {
                        std::vector<std::uint32_t> body;
                        if (masked) body = {MoveExecLo, EvenLanes};
                        body.insert(body.end(), {0xd8000000u | (opcode << 18u), CompareOperands, WaitLds, DsWriteB32, WriteReturn});
                        Options options;
                        options.waveSize = waveSize;
                        options.threads = threads;
                        options.ldsDwords = ldsDwords;
                        options.moltenVk = true;
                        const auto with = Compile(body, options);
                        options.arithmetic = false;
                        const auto without = Compile(body, options);
                        const auto label = "LDS opcode " + std::to_string(opcode) + ", wave" + std::to_string(waveSize) + ", " + std::to_string(threads) + " threads, " + std::to_string(ldsDwords) + " LDS dwords" + (masked ? ", masked" : "");
                        Require(with == without, label + ": the Metal text depends on the target's subgroup arithmetic");
                    }
                }
            }
        }
    }
}

}

int main() {
    try {
        CheckUnusedReturnIsUnchanged();
        CheckLockedProgramsAreUnchanged();
        CheckWave64MetalText();
        CheckMetalTextWithoutArithmetic();
        CheckMetalRoundsAreOrdered();
        std::puts("LDS atomic lane order tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "SpirvLdsAtomicLaneOrder: %s\n", error.what());
        return 1;
    }
}
