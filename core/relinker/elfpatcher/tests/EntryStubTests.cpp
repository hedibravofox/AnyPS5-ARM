#include <elfpatcher/general/EntryStubBuilder.hpp>
#include <domain/Types.hpp>
#include <io/BufferUtils.hpp>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

void require(const bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

bool bytesAt(const std::vector<std::uint8_t>& stub, std::size_t& offset, const std::vector<std::uint8_t>& expected) {
    if (offset + expected.size() > stub.size() || std::memcmp(stub.data() + offset, expected.data(), expected.size()) != 0) return false;
    offset += expected.size();
    return true;
}

void stubEntersThroughTheMainStackSlot() {
    constexpr std::uint64_t stubVaddr = 0xb32db98;
    constexpr std::uint64_t entryVaddr = 0x80;
    constexpr std::uint64_t slotVaddr = 0xb32d000;
    const auto stub = Elfpatcher::EntryStubBuilder().BuildEntryStub(stubVaddr, entryVaddr, slotVaddr);
    std::size_t offset = 0;
    const auto ripTarget = [&](const std::vector<std::uint8_t>& opcode, const std::string& what) {
        require(bytesAt(stub, offset, opcode), "the stub does not " + what);
        std::int32_t rel32 = 0;
        require(offset + sizeof(rel32) <= stub.size(), "the stub ends inside a displacement");
        std::memcpy(&rel32, stub.data() + offset, sizeof(rel32));
        offset += sizeof(rel32);
        return stubVaddr + offset + static_cast<std::int64_t>(rel32);
    };
    require(bytesAt(stub, offset, {0x48, 0x89, 0xe7}), "the stub does not pass the initial stack pointer in rdi");
    require(bytesAt(stub, offset, {0x48, 0x83, 0xe4, 0xf0}), "the stub does not align the stack to 16 bytes");
    require(bytesAt(stub, offset, {0x6a, 0x00, 0x6a, 0x00}), "the stub does not push a zero frame record");
    require(bytesAt(stub, offset, {0x48, 0x89, 0xe5}), "the stub does not point rbp at the zero frame record");
    require(ripTarget({0x48, 0x8d, 0x35}, "load the entry point into rsi") == entryVaddr, "the stub passes the wrong entry point");
    require(bytesAt(stub, offset, {0x48, 0x83, 0xec, 0x10, 0x0f, 0xae, 0x1c, 0x24,
                                   0xc7, 0x44, 0x24, 0x04, 0xc0, 0x9f, 0x00, 0x00,
                                   0x0f, 0xae, 0x54, 0x24, 0x04}),
            "the stub does not initialize MXCSR before guest entry");
    require(ripTarget({0xff, 0x15}, "call through the main stack entry slot") == slotVaddr, "the stub calls through the wrong slot");
    require(bytesAt(stub, offset, {0x0f, 0xae, 0x14, 0x24, 0x48, 0x83, 0xc4, 0x10}),
            "the stub does not restore host MXCSR after guest entry");
    require(bytesAt(stub, offset, {0x0f, 0x0b}) && offset == stub.size(), "the stub does not end with ud2 after the call");
}

void stubTerminatesTheFrameChain() {
    constexpr std::uint64_t stubVaddr = 0xb32db98;
    constexpr std::uint64_t entryVaddr = 0x80;
    const auto stub = Elfpatcher::EntryStubBuilder().BuildEntryStub(stubVaddr, entryVaddr, std::nullopt);
    std::size_t offset = 0;
    require(bytesAt(stub, offset, {0x48, 0x89, 0xe7}), "the stub does not pass the initial stack pointer in rdi");
    require(bytesAt(stub, offset, {0x48, 0x83, 0xe4, 0xf0}), "the stub does not align the stack to 16 bytes");
    require(bytesAt(stub, offset, {0x6a, 0x00, 0x6a, 0x00}), "the stub does not push a zero frame record");
    require(bytesAt(stub, offset, {0x48, 0x89, 0xe5}), "the stub does not point rbp at the zero frame record");
    require(bytesAt(stub, offset, {0x48, 0x31, 0xf6}), "the stub does not clear rsi");
    require(bytesAt(stub, offset, {0x48, 0x83, 0xec, 0x10, 0x0f, 0xae, 0x1c, 0x24,
                                   0xc7, 0x44, 0x24, 0x04, 0xc0, 0x9f, 0x00, 0x00,
                                   0x0f, 0xae, 0x54, 0x24, 0x04}),
            "the stub does not initialize MXCSR before guest entry");
    require(offset < stub.size() && stub[offset] == 0xe8, "the stub does not call the entry point");
    std::int32_t rel32 = 0;
    std::memcpy(&rel32, stub.data() + offset + 1, sizeof(rel32));
    offset += 5;
    require(stubVaddr + offset + static_cast<std::int64_t>(rel32) == entryVaddr, "the stub calls the wrong address");
    require(bytesAt(stub, offset, {0x0f, 0xae, 0x14, 0x24, 0x48, 0x83, 0xc4, 0x10}),
            "the stub does not restore host MXCSR after guest entry");
    require(bytesAt(stub, offset, {0x0f, 0x0b}) && offset == stub.size(), "the stub does not end with ud2 after the call");
}

void stubRejectsAnEntryBeyondTheWrapBoundary() {
    bool threw = false;
    try {
        static_cast<void>(Elfpatcher::EntryStubBuilder().BuildEntryStub(0x1000, 0xFFFFFFFFFFFFF000, std::nullopt));
    } catch (const Domain::RelinkerException& error) {
        threw = std::string(error.what()).find("rel32") != std::string::npos;
    }
    require(threw, "an entry point more than 2^63 from the stub was accepted with a wrapped displacement");
}

}

int main() {
    try {
        stubEntersThroughTheMainStackSlot();
        stubTerminatesTheFrameChain();
        stubRejectsAnEntryBeyondTheWrapBoundary();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
