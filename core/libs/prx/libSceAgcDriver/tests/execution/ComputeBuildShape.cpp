#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("compute build shape: " + message);
}

void FormatsTheDetails() {
    const auto atUse = AgcDriver::ComputePipelineBuildDetails(0x1064a9b000ull, AgcDriver::ComputeBuildOrigin::AtUse);
    Require(atUse == "program 0x1064a9b000, at use", "a build at use was described as \"" + atUse + "\"");
    const auto ahead = AgcDriver::ComputePipelineBuildDetails(0x1064a9b000ull, AgcDriver::ComputeBuildOrigin::Ahead);
    Require(ahead == "program 0x1064a9b000, ahead", "a build ahead was described as \"" + ahead + "\"");
    const auto replayed = AgcDriver::ComputePipelineBuildDetails(0, AgcDriver::ComputeBuildOrigin::JournalReplay);
    Require(replayed == "program 0x0, journal replay", "a journal replay build was described as \"" + replayed + "\"");
}

}

int main() {
    try {
        FormatsTheDetails();
        std::cout << "compute build shape tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
