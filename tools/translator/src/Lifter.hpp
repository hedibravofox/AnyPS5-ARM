#ifndef TOOLS_TRANSLATOR_SRC_LIFTER_HPP
#define TOOLS_TRANSLATOR_SRC_LIFTER_HPP

#include "Elf.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace llvm {
class LLVMContext;
class Module;
}

namespace Translator {

struct Statistics {
    std::size_t functions = 0;
    std::size_t instructions = 0;
    std::map<std::string, std::size_t> unsupported;
    std::map<std::string, std::uint64_t> unsupportedFirst;
    std::size_t functionsWithUnsupported = 0;
    std::size_t unwindFunctions = 0, seedsRejected = 0, landingPads = 0, routines = 0;
    std::size_t instructionsInFunctionsWithUnsupported = 0;
    std::size_t memoryStack = 0, memoryRip = 0, memoryOther = 0;
    std::size_t memoryLoadsOther = 0, memoryStoresOther = 0;
    std::size_t functionsWithoutFrame = 0, memoryRbpGeneral = 0, memoryRbpGeneralLoads = 0;
    std::size_t locked = 0, fences = 0, xchgMemory = 0, indirectCalls = 0, indirectJumps = 0, provenSwitches = 0, provenTargets = 0, strings = 0;
    std::map<std::string, std::size_t> mnemonics;
    std::vector<std::pair<std::size_t, std::uint64_t>> largest;
    std::map<std::uint64_t, std::set<std::string>> unsupportedByFunction;
};

// Lifts the guest's x86-64 functions to LLVM IR over GuestState (runtime/GuestState.hpp). Each guest
// function becomes `void g_<offset>(GuestState*)`; aps5_guest_functions maps guest offsets to them.
class Lifter {
public:
    Lifter(const Elf& elf, llvm::LLVMContext& context);
    ~Lifter();

    void Discover();
    void SaveDiscovery(const std::string& path) const;
    void LoadDiscovery(const std::string& path);
    std::unique_ptr<llvm::Module> Lift(bool censusOnly = false);
    const Statistics& Stats() const { return stats; }
    void SetShard(std::size_t index, std::size_t count) {
        shardIndex = index;
        shardCount = count;
    }

private:
    bool Owns(std::uint64_t before, std::uint64_t total, std::uint64_t offset) const;
    std::set<std::uint64_t> loadedOwned;
    bool loaded = false;
    struct Impl;
    std::unique_ptr<Impl> impl;
    Statistics stats;
    std::size_t shardIndex = 0, shardCount = 1;
};

}

#endif
