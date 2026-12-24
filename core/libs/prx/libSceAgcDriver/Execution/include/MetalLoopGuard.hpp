#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALLOOPGUARD_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALLOOPGUARD_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace AgcDriver::Metal {

struct LoopGuardReport {
    std::uint32_t stopped = 0;
    std::uint32_t mostRounds = 0;
    std::uint32_t program = 0;
    std::uint32_t loop = 0;
    std::uint32_t written = 0;
};

struct GuardedSource {
    std::string text;
    std::vector<std::uint32_t> lines;
    std::uint32_t laneLoops = 0;
    std::uint32_t groupLoops = 0;
};

constexpr std::uint32_t LongestLoopGuard = 1u << 30u;

std::uint32_t LoopGuardRounds(const char* setting);
GuardedSource GuardLoops(const std::string& source, std::uint32_t rounds, std::uint64_t reportAddress, std::uint32_t program);

class ProgramAddressScope {
public:
    explicit ProgramAddressScope(std::uint64_t address);
    ~ProgramAddressScope();
    ProgramAddressScope(const ProgramAddressScope&) = delete;
    ProgramAddressScope& operator=(const ProgramAddressScope&) = delete;
    static std::uint64_t Current();

private:
    std::uint64_t previous;
};

}

#endif
