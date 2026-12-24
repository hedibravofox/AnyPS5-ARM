#include "BdaTests.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include <cstddef>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <string>

namespace {

using AgcDriver::Graphics::Require;
namespace GuestMemory = AgcDriver::GuestMemory;

void checkLiveStack(std::uintptr_t stackBottom, std::uintptr_t stackTop, std::uintptr_t guardEnd) {
    alignas(16) volatile std::uint64_t packet[2] = {1, 2};
    const auto* address = const_cast<const std::uint64_t*>(packet);
    Require(GuestMemory::Accessible(address, sizeof(packet)) && GuestMemory::Accessible(address, sizeof(packet), true), "a live stack frame is not accessible");
    GuestMemory::CheckRange(address, sizeof(packet), alignof(std::uint64_t), true);
    if (stackTop == 0) return;
    Require(GuestMemory::Accessible(reinterpret_cast<const void*>(stackTop - 16), 16, true), "the top of the live stack is not accessible");
    Require(!GuestMemory::Accessible(reinterpret_cast<const void*>(stackTop - 16), 32), "a range past the stack's top counts as accessible");
    Require(!GuestMemory::Accessible(reinterpret_cast<const void*>(stackTop), guardEnd - stackTop), "the page above the stack counts as accessible");
    Require(!GuestMemory::Accessible(reinterpret_cast<const void*>(stackBottom), 16), "an inaccessible page of the stack below the live frames counts as accessible");
    bool rejected = false;
    try {
        GuestMemory::CheckRange(reinterpret_cast<const void*>(stackTop - 8), 16, 8);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    Require(rejected, "CheckRange accepted a range past the stack's top");
}

}

void RunLiveStackAccessTests() {
    checkLiveStack(0, 0, 0);
}
