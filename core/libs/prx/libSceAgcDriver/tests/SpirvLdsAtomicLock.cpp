#include "MslText.hpp"
#include "Recompiler.hpp"
#include <spirv/unified1/spirv.hpp>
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

struct LockFence {
    std::uint32_t scope = 0u;
    std::uint32_t semantics = 0u;
    std::size_t accessesBefore = 0;
};

struct LockRegion {
    std::vector<LockFence> fences;
    std::size_t accesses = 0;
};

struct Usage {
    std::vector<LockRegion> regions;
    std::size_t elects = 0;
    std::size_t exchanges = 0;
    std::size_t releases = 0;
    std::size_t storeReleases = 0;
    std::size_t adds = 0;
    bool addBetweenLock = false;
    bool lockInitIsLaneZero = false;
    bool fenceBetweenLock = false;
    bool releaseWithoutReleaseSemantics = false;
};

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

RecompileResult RecompileProgram(std::span<const std::uint32_t> code, bool ldsLockFences) {
    const std::array<std::uint32_t, 7> capabilities{spv::CapabilityShader, spv::CapabilityGroupNonUniform, spv::CapabilityGroupNonUniformBallot, spv::CapabilityGroupNonUniformShuffle, spv::CapabilityInt64, spv::CapabilityPhysicalStorageBufferAddresses, spv::CapabilityStorageBuffer8BitAccess};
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
    request.target.mslModules = true;
    request.layout = {0, 0, 0, 128};
    request.useCache = false;
    auto result = Recompile(request);
    Require(!result.spirv.empty(), "the LDS atomic program did not recompile");
    return result;
}

Usage Scan(std::span<const std::uint32_t> words) {
    Usage usage;
    bool locked = false;
    std::uint32_t localIndexVariable = 0u;
    std::uint32_t localIndexLoad = 0u;
    std::uint32_t u32Type = 0u;
    std::uint32_t zero = 0u;
    std::uint32_t laneZeroCondition = 0u;
    std::uint32_t laneZeroBody = 0u;
    std::uint32_t lockPointer = 0u;
    std::map<std::uint32_t, std::uint32_t> constants;
    std::uint32_t faultFunction = 0u;
    bool inFaultFunction = false;
    for (std::size_t cursor = 5; cursor < words.size();) {
        const auto count = words[cursor] >> spv::WordCountShift;
        const auto op = static_cast<spv::Op>(words[cursor] & spv::OpCodeMask);
        Require(count != 0 && cursor + count <= words.size(), "truncated SPIR-V instruction");
        if (op == spv::OpName && count >= 3u && std::string_view(reinterpret_cast<const char*>(words.data() + cursor + 2u)) == "record_bda_fault") faultFunction = words[cursor + 1u];
        if (op == spv::OpFunction && count >= 3u) inFaultFunction = words[cursor + 2u] == faultFunction;
        if (inFaultFunction) {
            cursor += count;
            continue;
        }
        if (op == spv::OpDecorate && count >= 4u && words[cursor + 2u] == spv::DecorationBuiltIn && words[cursor + 3u] == spv::BuiltInLocalInvocationIndex) {
            localIndexVariable = words[cursor + 1u];
        }
        if (op == spv::OpTypeInt && count >= 4u && words[cursor + 2u] == 32u && words[cursor + 3u] == 0u) u32Type = words[cursor + 1u];
        if (op == spv::OpConstant && count >= 4u && words[cursor + 1u] == u32Type && words[cursor + 3u] == 0u) zero = words[cursor + 2u];
        if (op == spv::OpLoad && count >= 4u && words[cursor + 3u] == localIndexVariable) localIndexLoad = words[cursor + 2u];
        if (op == spv::OpIEqual && count >= 5u && ((words[cursor + 3u] == localIndexLoad && words[cursor + 4u] == zero) || (words[cursor + 4u] == localIndexLoad && words[cursor + 3u] == zero))) {
            laneZeroCondition = words[cursor + 2u];
        }
        if (op == spv::OpBranchConditional && count >= 4u && words[cursor + 1u] == laneZeroCondition) laneZeroBody = words[cursor + 2u];
        if (op == spv::OpConstant && count == 4) constants[words[cursor + 2]] = words[cursor + 3];
        if (op == spv::OpGroupNonUniformElect) ++usage.elects;
        if (locked && (op == spv::OpLoad || op == spv::OpStore || op == spv::OpAtomicIAdd || op == spv::OpAtomicCompareExchange)) ++usage.regions.back().accesses;
        if (op == spv::OpAtomicCompareExchange) {
            ++usage.exchanges;
            if (!locked) usage.regions.emplace_back();
            locked = true;
            if (count >= 4u) lockPointer = words[cursor + 3u];
        }
        if (op == spv::OpAtomicExchange) {
            ++usage.releases;
            const auto semantics = constants.find(words[cursor + 5]);
            if (semantics == constants.end() || (semantics->second & spv::MemorySemanticsReleaseMask) == 0) usage.releaseWithoutReleaseSemantics = true;
            locked = false;
        }
        if (op == spv::OpAtomicStore) {
            ++usage.storeReleases;
            locked = false;
        }
        if (op == spv::OpMemoryBarrier && locked) {
            usage.fenceBetweenLock = true;
            const auto scope = constants.find(words[cursor + 1]);
            const auto semantics = constants.find(words[cursor + 2]);
            Require(scope != constants.end() && semantics != constants.end(), "a memory barrier inside the workgroup lock has a non-constant scope or semantics");
            usage.regions.back().fences.push_back({scope->second, semantics->second, usage.regions.back().accesses});
        }
        if (op == spv::OpAtomicIAdd) {
            ++usage.adds;
            if (locked) usage.addBetweenLock = true;
        }
        cursor += count;
    }
    std::uint32_t lockBase = 0u;
    std::uint32_t lockIndex = 0u;
    for (std::size_t cursor = 5; cursor < words.size();) {
        const auto count = words[cursor] >> spv::WordCountShift;
        const auto op = static_cast<spv::Op>(words[cursor] & spv::OpCodeMask);
        if (op == spv::OpAccessChain && count >= 5u && words[cursor + 2u] == lockPointer) {
            lockBase = words[cursor + 3u];
            lockIndex = words[cursor + 4u];
            break;
        }
        cursor += count;
    }
    std::vector<std::uint32_t> lockPointers{lockPointer};
    for (std::size_t cursor = 5; cursor < words.size();) {
        const auto count = words[cursor] >> spv::WordCountShift;
        const auto op = static_cast<spv::Op>(words[cursor] & spv::OpCodeMask);
        if (op == spv::OpAccessChain && count >= 5u && words[cursor + 3u] == lockBase && words[cursor + 4u] == lockIndex) {
            lockPointers.push_back(words[cursor + 2u]);
        }
        cursor += count;
    }
    bool inLaneZeroBody = false;
    for (std::size_t cursor = 5; cursor < words.size();) {
        const auto count = words[cursor] >> spv::WordCountShift;
        const auto op = static_cast<spv::Op>(words[cursor] & spv::OpCodeMask);
        if (op == spv::OpLabel) inLaneZeroBody = words[cursor + 1u] == laneZeroBody;
        if (inLaneZeroBody && op == spv::OpStore && count >= 3u && std::find(lockPointers.begin(), lockPointers.end(), words[cursor + 1u]) != lockPointers.end()) usage.lockInitIsLaneZero = true;
        if (inLaneZeroBody && (op == spv::OpBranch || op == spv::OpBranchConditional || op == spv::OpReturn)) inLaneZeroBody = false;
        cursor += count;
    }
    return usage;
}

RecompileResult RecompileBody(std::initializer_list<std::uint32_t> body, bool ldsLockFences) {
    std::vector<std::uint32_t> code{0x7e020280u, 0x7e0402c1u, 0x7e060280u, 0x7e080281u};
    code.insert(code.end(), body);
    code.insert(code.end(), {0xbf8cc07fu, 0xbf810000u});
    return RecompileProgram(code, ldsLockFences);
}

Usage Compile(std::initializer_list<std::uint32_t> body, bool ldsLockFences = false) {
    const auto result = RecompileBody(body, ldsLockFences);
    const std::vector<std::uint32_t> words(result.spirv.Words().begin(), result.spirv.Words().end());
    return Scan(words);
}

void Check64BitOnlyLocks() {
    const auto usage = Compile({DsAddU64, DsOperands});
    Require(usage.elects == 1 && usage.exchanges == 1 && usage.releases == 1, "a ds_add_u64 is not serialised by one elected lane taking the workgroup lock");
    Require(usage.lockInitIsLaneZero, "the workgroup lock is not initialized by only local invocation zero");
    Require(usage.storeReleases == 0 && !usage.releaseWithoutReleaseSemantics, "the workgroup lock is not released by an exchange with release semantics: atomic stores " + std::to_string(usage.storeReleases));
    Require(!usage.fenceBetweenLock, "a ds_add_u64 emits a memory barrier while it holds the workgroup lock");
}

void Check32BitTakesLockWith64Bit() {
    const auto usage = Compile({DsAddU64, DsOperands, DsAddU32Hi, DsOperand32});
    Require(usage.elects == 2 && usage.exchanges == 2 && usage.releases == 2, "ds_add_u32 in a program with ds_add_u64 does not take the workgroup lock: elect " + std::to_string(usage.elects) + ", lock acquire " + std::to_string(usage.exchanges) + ", lock release " + std::to_string(usage.releases) + ", expected 2 each");
    Require(usage.adds == 1 && usage.addBetweenLock, "the 32-bit OpAtomicIAdd is not between the lock acquire and the lock release");
    Require(!usage.fenceBetweenLock, "ds_add_u32 emits a memory barrier while it holds the workgroup lock");
}

void CheckOtherUpdatePathTakesLock() {
    const auto usage = Compile({DsAddU64, DsOperands, DsIncU32Hi, DsOperand32});
    Require(usage.elects == 2 && usage.exchanges >= 2 && usage.releases == 2, "ds_inc_u32 in a program with ds_add_u64 does not take the workgroup lock: elect " + std::to_string(usage.elects) + ", lock release " + std::to_string(usage.releases) + ", expected 2 each");
    Require(!usage.fenceBetweenLock, "ds_inc_u32 emits a memory barrier while it holds the workgroup lock");
}

void CheckFlatAtomicTakesLockWith64Bit() {
    const auto usage = Compile({DsAddU64, DsOperands, FlatAtomicAddU32, FlatAtomicOperands});
    Require(usage.elects == 2, "a 32-bit flat atomic into the LDS aperture in a program with ds_add_u64 does not take the workgroup lock: elect " + std::to_string(usage.elects) + ", expected 2");
    Require(!usage.fenceBetweenLock, "a 32-bit flat atomic into the LDS aperture emits a memory barrier while it holds the workgroup lock");
}

void RequireFencedRegions(const Usage& usage, std::size_t expected, const std::string& name) {
    Require(usage.regions.size() == expected, name + " with LDS lock fences took the workgroup lock " + std::to_string(usage.regions.size()) + " times, expected " + std::to_string(expected));
    for (const auto& region : usage.regions) {
        Require(region.fences.size() == 2, name + " with LDS lock fences emitted " + std::to_string(region.fences.size()) + " memory barriers inside the workgroup lock, expected 2");
        const auto& acquire = region.fences.front();
        const auto& release = region.fences.back();
        Require(acquire.scope == spv::ScopeWorkgroup && release.scope == spv::ScopeWorkgroup, name + " with LDS lock fences emitted a lock fence that is not workgroup scope");
        Require((acquire.semantics & spv::MemorySemanticsAcquireMask) != 0 && (acquire.semantics & spv::MemorySemanticsWorkgroupMemoryMask) != 0, name + " with LDS lock fences does not start its critical section with an acquire fence on workgroup memory");
        Require((release.semantics & spv::MemorySemanticsReleaseMask) != 0 && (release.semantics & spv::MemorySemanticsWorkgroupMemoryMask) != 0, name + " with LDS lock fences does not end its critical section with a release fence on workgroup memory");
        Require(region.accesses != 0 && acquire.accessesBefore == 0 && release.accessesBefore == region.accesses, name + " with LDS lock fences accesses LDS outside the fences inside the workgroup lock");
    }
}

void CheckLockFences() {
    RequireFencedRegions(Compile({DsAddU64, DsOperands}, true), 1, "ds_add_u64");
    const auto mixed = Compile({DsAddU64, DsOperands, DsAddU32Hi, DsOperand32}, true);
    RequireFencedRegions(mixed, 2, "ds_add_u32 with ds_add_u64");
    Require(mixed.adds == 1 && mixed.addBetweenLock, "with LDS lock fences, the 32-bit OpAtomicIAdd is not between the lock acquire and the lock release");
    const auto unfenced = Compile({DsAddU32Hi, DsOperand32}, true);
    Require(unfenced.regions.empty() && !unfenced.fenceBetweenLock, "with LDS lock fences, a program with only ds_add_u32 got a workgroup lock");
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

void CheckFlatAtomicOnlyIsUnchanged() {
    const auto usage = Compile({FlatAtomicAddU32, FlatAtomicOperands});
    Require(usage.elects == 0, "a program with only a 32-bit flat atomic got a workgroup lock: elect " + std::to_string(usage.elects));
}

void Check32BitOnlyIsUnchanged() {
    const auto add = Compile({DsAddU32Hi, DsOperand32});
    Require(add.elects == 0 && add.exchanges == 0 && add.releases == 0 && add.adds == 1, "a program with only ds_add_u32 got a workgroup lock: elect " + std::to_string(add.elects) + ", lock acquire " + std::to_string(add.exchanges) + ", lock release " + std::to_string(add.releases) + ", native add " + std::to_string(add.adds));
    const auto inc = Compile({DsIncU32Hi, DsOperand32});
    Require(inc.elects == 0 && inc.releases == 0, "a program with only ds_inc_u32 got a workgroup lock: elect " + std::to_string(inc.elects) + ", lock release " + std::to_string(inc.releases));
}

}

int main() {
    try {
        Check64BitOnlyLocks();
        Check32BitTakesLockWith64Bit();
        CheckOtherUpdatePathTakesLock();
        CheckFlatAtomicTakesLockWith64Bit();
        CheckFlatAtomicOnlyIsUnchanged();
        Check32BitOnlyIsUnchanged();
        CheckLockFences();
        CheckMetalLocks();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "SpirvLdsAtomicLock: %s\n", error.what());
        return 1;
    }
    std::puts("SpirvLdsAtomicLock: 32-bit LDS atomics take the 64-bit workgroup lock only in programs with a 64-bit LDS atomic");
    return 0;
}
