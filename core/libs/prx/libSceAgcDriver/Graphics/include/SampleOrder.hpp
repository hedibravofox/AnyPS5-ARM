#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_SAMPLEORDER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_SAMPLEORDER_HPP

#include "prx/libSceAgcDriver/Graphics/include/State.hpp"
#include <array>
#include <cstdint>
#include <memory>

namespace AgcDriver::Graphics {

struct HostSampleLocations {
    VkExtent2D grid{1, 1};
    SampleOrder order{};
};

struct DepthSampleLocations {
    VkImage image = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    std::uint32_t samples = 1;
    VkExtent2D grid{1, 1};
    std::array<VkSampleLocationEXT, 32> locations{};
    std::shared_ptr<void> keep;
};

HostSampleLocations HostSampleLocationsFor(const Context& context, const State& state);
bool HostsSampleLocationGrid(VkExtent2D largestGrid);
void RecordDepthSampleLocations(const Context& context, VkCommandBuffer commands, const DepthSampleLocations& depth);

}

#endif
