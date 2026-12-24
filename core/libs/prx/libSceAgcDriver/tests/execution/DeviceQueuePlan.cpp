#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;

constexpr VkQueueFlags Graphics = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;

struct Case {
    const char* name;
    std::uint32_t queues;
    bool window;
    std::uint32_t mainCount;
    bool present;
    std::uint32_t presentIndex;
};

VkQueueFamilyProperties family(VkQueueFlags flags, std::uint32_t queues) {
    VkQueueFamilyProperties properties{};
    properties.queueFlags = flags;
    properties.queueCount = queues;
    return properties;
}

std::string describe(const AgcDriver::DeviceQueuePlan& plan) {
    return "main " + std::to_string(plan.mainCount) + " queues, present " + (plan.present ? std::to_string(plan.presentIndex) : std::string("none"));
}

void check(const Case& test) {
    const std::vector<VkQueueFamilyProperties> families{family(Graphics, test.queues), family(VK_QUEUE_TRANSFER_BIT, 1)};
    const auto plan = AgcDriver::PlanDeviceQueues(families, 0, test.window);
    const bool expected = plan.mainCount == test.mainCount && plan.present == test.present && (!test.present || plan.presentIndex == test.presentIndex);
    Require(expected, std::string("device queue plan, ") + test.name + ": got " + describe(plan));
}

}

int main() {
    try {
        const std::vector<Case> cases{
            {"one queue without a window", 1, false, 1, false, 0},
            {"three queues without a window", 3, false, 1, false, 0},
            {"one queue with a window", 1, true, 1, false, 0},
            {"two queues with a window", 2, true, 2, true, 1},
            {"three queues with a window", 3, true, 2, true, 1},
        };
        for (const auto& test : cases) check(test);
        std::puts("device queue plan tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
