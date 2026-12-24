#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
constexpr std::size_t BlockBytes = 65536;
constexpr std::uint32_t LaneBytes = 16;
constexpr std::uint32_t ResultOffset = 64;
constexpr std::uint32_t Groups = 8;
constexpr std::uint32_t Word3 = 0x31016facu;
constexpr std::uint64_t Untouched = 0xa5a5a5a5a5a5a5a5ull;
constexpr std::uint32_t LaneOffset = 0x34020084u;
constexpr std::uint32_t SharedOffset = 0x7e020280u;

class GuestBlock {
public:
    GuestBlock() {
        block = static_cast<std::uint8_t*>(std::aligned_alloc(BlockBytes, BlockBytes));
        Require(block != nullptr, "GPU descriptor atomics: cannot allocate guest memory");
        std::memset(block, 0, BlockBytes);
        GuestAllocations::Mutation().Add(block, BlockBytes, true, true, true);
    }

    ~GuestBlock() {
        GuestAllocations::Mutation().Remove(block);
        std::free(block);
    }

    GuestBlock(const GuestBlock&) = delete;
    GuestBlock& operator=(const GuestBlock&) = delete;
    std::uint32_t* Descriptor() { return reinterpret_cast<std::uint32_t*>(block); }
    std::uint64_t* Input() { return reinterpret_cast<std::uint64_t*>(block + 256); }
    std::uint64_t* Results() { return Input() + ResultOffset / sizeof(std::uint64_t); }
    std::uint64_t* Memory() { return reinterpret_cast<std::uint64_t*>(block + 512); }

private:
    std::uint8_t* block = nullptr;
};

using Next = std::uint64_t (*)(std::uint64_t old, std::uint64_t value, std::uint64_t comparator);

struct Operation {
    const char* name;
    std::uint32_t opcode;
    Next next;
};

constexpr std::array Split{
    Operation{"and", 0x59u, [](std::uint64_t old, std::uint64_t value, std::uint64_t) { return old & value; }},
    Operation{"or", 0x5au, [](std::uint64_t old, std::uint64_t value, std::uint64_t) { return old | value; }},
    Operation{"xor", 0x5bu, [](std::uint64_t old, std::uint64_t value, std::uint64_t) { return old ^ value; }},
};

constexpr std::array Locked{
    Operation{"swap", 0x50u, [](std::uint64_t, std::uint64_t value, std::uint64_t) { return value; }},
    Operation{"compare swap", 0x51u, [](std::uint64_t old, std::uint64_t value, std::uint64_t comparator) { return old == comparator ? value : old; }},
    Operation{"add", 0x52u, [](std::uint64_t old, std::uint64_t value, std::uint64_t) { return old + value; }},
    Operation{"subtract", 0x53u, [](std::uint64_t old, std::uint64_t value, std::uint64_t) { return old - value; }},
    Operation{"signed minimum", 0x55u, [](std::uint64_t old, std::uint64_t value, std::uint64_t) { return static_cast<std::int64_t>(value) < static_cast<std::int64_t>(old) ? value : old; }},
    Operation{"unsigned minimum", 0x56u, [](std::uint64_t old, std::uint64_t value, std::uint64_t) { return std::min(old, value); }},
    Operation{"signed maximum", 0x57u, [](std::uint64_t old, std::uint64_t value, std::uint64_t) { return static_cast<std::int64_t>(value) > static_cast<std::int64_t>(old) ? value : old; }},
    Operation{"unsigned maximum", 0x58u, [](std::uint64_t old, std::uint64_t value, std::uint64_t) { return std::max(old, value); }},
    Operation{"and", 0x59u, Split[0].next},
    Operation{"or", 0x5au, Split[1].next},
    Operation{"xor", 0x5bu, Split[2].next},
    Operation{"increment", 0x5cu, [](std::uint64_t old, std::uint64_t value, std::uint64_t) { return old >= value ? 0u : old + 1u; }},
    Operation{"decrement", 0x5du, [](std::uint64_t old, std::uint64_t value, std::uint64_t) { return old == 0u || old > value ? value : old - 1u; }},
};

std::array<std::uint32_t, 4> Descriptor(const void* pointer, std::uint32_t bytes) {
    const auto address = reinterpret_cast<std::uintptr_t>(pointer);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), bytes, Word3};
}

ShaderRecompiler::RecompileResult Compile(AgcDriver::VulkanDevice& device, GuestBlock& guest, const Operation& operation, std::uint32_t lanes, bool returns, bool shared) {
    std::vector<std::uint32_t> code{
        0xe0340000u, 0x80010200u, shared ? SharedOffset : LaneOffset, 0xe0381000u, 0x80030401u, 0xbf8c3f70u, 0x7e140502u, 0x7e160503u,
        0xe0001000u | (operation.opcode << 18u) | (returns ? 0x4000u : 0u), 0x80020401u,
    };
    if (returns) code.insert(code.end(), {0xbf8c3f70u, 0xe0741000u | ResultOffset, 0x80030401u});
    code.push_back(0xbf810000u);
    std::array<std::uint32_t, 16> userData{};
    const auto descriptor = Descriptor(guest.Descriptor(), 8u);
    const auto memory = Descriptor(guest.Memory(), 0u);
    const auto input = Descriptor(guest.Input(), 2u * ResultOffset);
    std::copy(descriptor.begin(), descriptor.end(), userData.begin() + 4u);
    std::copy(memory.begin(), memory.end(), userData.begin() + 8u);
    std::copy(input.begin(), input.end(), userData.begin() + 12u);
    const std::span<const std::uint32_t> words(code);
    const std::array<ShaderRecompiler::MemoryRegion, 1> regions{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(words)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{lanes, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    ShaderRecompiler::RecompileRequest request{
        {ShaderRecompiler::ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), words, 0u, {}},
        {32u, 0u, userData, compute, std::nullopt, std::nullopt, regions},
        device.Target(), {0u, 0u, 0u, 128u},
    };
    request.useCache = false;
    auto result = ShaderRecompiler::Recompile(request);
    if (device.Target().mslModules) Require(!result.msl.empty(), std::string("GPU descriptor atomics: ") + operation.name + " was not written as MSL: " + std::string(result.mslRefusal));
    return result;
}

void RunLanes(AgcDriver::VulkanDevice& device, GuestBlock& guest, const Operation& operation, bool returns) {
    constexpr std::uint32_t Lanes = 2;
    struct Values {
        std::uint64_t old;
        std::uint64_t value;
        std::uint64_t comparator;
    };
    constexpr std::array<std::array<Values, Lanes>, 3> Inputs{{
        {{{0x00000001ffffffffull, 0x0000000000000001ull, 0x00000001ffffffffull}, {0x8000000000000000ull, 0x7fffffff00000001ull, 0x8000000000000001ull}}},
        {{{0x0000000000000000ull, 0x0123456789abcdefull, 0x0000000100000000ull}, {0xfedcba9876543210ull, 0xfedcba9876543210ull, 0xfedcba9876543210ull}}},
        {{{0x1234567800000000ull, 0xffffffff00000000ull, 0x1234567800000000ull}, {0x00000000ffffffffull, 0x00000001fffffffeull, 0x00000000fffffffeull}}},
    }};
    const auto shader = Compile(device, guest, operation, Lanes, returns, false);
    for (std::size_t set = 0; set < Inputs.size(); ++set) {
        for (const auto records : {24u, 23u, 7u}) {
            guest.Descriptor()[0] = records;
            guest.Descriptor()[1] = Word3;
            std::fill_n(guest.Memory(), 8u, Untouched);
            std::fill_n(guest.Results(), 4u, Untouched);
            for (std::uint32_t lane = 0; lane < Lanes; ++lane) {
                guest.Input()[lane * 2u] = Inputs[set][lane].value;
                guest.Input()[lane * 2u + 1u] = Inputs[set][lane].comparator;
                guest.Memory()[lane * 2u] = Inputs[set][lane].old;
            }
            device.Dispatch(shader, 1u, 1u, 1u);
            device.WaitIdle();
            for (std::uint32_t lane = 0; lane < Lanes; ++lane) {
                const auto& input = Inputs[set][lane];
                const bool inside = lane * LaneBytes + sizeof(std::uint64_t) <= records;
                const auto context = std::string("GPU descriptor atomics: ") + operation.name + " set " + std::to_string(set) + " records " + std::to_string(records) + " lane " + std::to_string(lane);
                const auto expected = inside ? operation.next(input.old, input.value, input.comparator) : input.old;
                Require(guest.Memory()[lane * 2u] == expected, context + " left " + std::to_string(guest.Memory()[lane * 2u]) + ", expected " + std::to_string(expected));
                Require(guest.Memory()[lane * 2u + 1u] == Untouched, context + " changed the next qword");
                if (!returns) continue;
                const auto old = inside ? input.old : 0u;
                Require(guest.Results()[lane * 2u] == old, context + " returned " + std::to_string(guest.Results()[lane * 2u]) + ", expected " + std::to_string(old));
            }
        }
    }
}

void RunShared(AgcDriver::VulkanDevice& device, GuestBlock& guest) {
    constexpr std::uint32_t Lanes = 32;
    constexpr std::uint64_t Start = 0x00000000fffffff0ull;
    constexpr std::uint64_t Step = 0x0000000100000003ull;
    const auto shader = Compile(device, guest, Locked[2], Lanes, false, true);
    guest.Descriptor()[0] = sizeof(std::uint64_t);
    guest.Descriptor()[1] = Word3;
    guest.Input()[0] = Step;
    guest.Memory()[0] = Start;
    device.Dispatch(shader, Groups, 1u, 1u);
    device.WaitIdle();
    const auto expected = Start + Step * Lanes * Groups;
    Require(guest.Memory()[0] == expected, "GPU descriptor atomics: a shared sum is " + std::to_string(guest.Memory()[0]) + ", expected " + std::to_string(expected));
}

}

int main(int argc, char** argv) {
    try {
        const bool locked = argc == 2 && std::string_view(argv[1]) == "--locked";
        Require(argc == 1 || locked, "GPU descriptor atomics: unknown argument");
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        GuestBlock guest;
        if (locked) {
            for (const auto& operation : Locked) RunLanes(*device, guest, operation, true);
            RunShared(*device, guest);
        } else {
            for (const auto& operation : Split) RunLanes(*device, guest, operation, false);
        }
        std::printf("GPU descriptor atomics %s passed\n", locked ? "with a lock" : "in halves");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
