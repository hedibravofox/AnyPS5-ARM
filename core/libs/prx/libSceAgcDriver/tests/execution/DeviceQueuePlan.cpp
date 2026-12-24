#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;

constexpr VkQueueFlags Graphics = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
constexpr VkQueueFlags Sparse = VK_QUEUE_SPARSE_BINDING_BIT;
constexpr std::uint32_t Own = VK_QUEUE_FAMILY_IGNORED;

struct Case {
    const char* name;
    std::vector<VkQueueFamilyProperties> families;
    bool sparseBinding;
    std::uint32_t sparseFamily;
};

VkQueueFamilyProperties family(VkQueueFlags flags, std::uint32_t queues) {
    VkQueueFamilyProperties properties{};
    properties.queueFlags = flags;
    properties.queueCount = queues;
    return properties;
}

std::string describe(const AgcDriver::DeviceQueuePlan& plan) {
    return "main " + std::to_string(plan.mainCount) + " queues, present " + (plan.present ? std::to_string(plan.presentIndex) : std::string("none")) + ", sparse " + (!plan.sparseBinding ? std::string("none") : plan.sparseFamily == Own ? std::string("on the main queue") : std::to_string(plan.sparseFamily));
}

void check(const Case& test) {
    const auto plan = AgcDriver::PlanDeviceQueues(test.families, 0, true, false);
    const auto dense = AgcDriver::PlanDeviceQueues(test.families, 0, false, false);
    Require(plan.mainCount == dense.mainCount, std::string("device queue plan, ") + test.name + ": sparse binding changed the queues: " + describe(dense) + " without it, " + describe(plan) + " with it");
    Require(!dense.sparseBinding && dense.sparseFamily == Own, std::string("device queue plan, ") + test.name + ": a device without sparse binding got a sparse queue: " + describe(dense));
    const bool expected = plan.mainCount == 1 && plan.sparseBinding == test.sparseBinding && plan.sparseFamily == test.sparseFamily;
    Require(expected && !plan.present, std::string("device queue plan, ") + test.name + ": got " + describe(plan));
    const auto windowed = AgcDriver::PlanDeviceQueues(test.families, 0, true, true);
    const bool kept = windowed.sparseBinding == plan.sparseBinding && windowed.sparseFamily == plan.sparseFamily;
    const bool counted = windowed.present ? windowed.presentIndex == plan.mainCount && windowed.mainCount == plan.mainCount + 1 : windowed.mainCount == plan.mainCount && plan.mainCount >= test.families[0].queueCount;
    Require(kept && counted, std::string("device queue plan, ") + test.name + ": a window changed more than the presentation queue: " + describe(plan) + " without it, " + describe(windowed) + " with it");
}

struct WindowCase {
    const char* name;
    std::vector<VkQueueFamilyProperties> families;
    std::uint32_t mainCount;
    bool present;
    std::uint32_t presentIndex;
    std::uint32_t sparseFamily;
};

void check(const WindowCase& test) {
    const auto plan = AgcDriver::PlanDeviceQueues(test.families, 0, true, true);
    const bool expected = plan.mainCount == test.mainCount && plan.present == test.present && (!test.present || plan.presentIndex == test.presentIndex) && plan.sparseFamily == test.sparseFamily;
    Require(expected, std::string("device queue plan with a window, ") + test.name + ": got " + describe(plan));
}

}

int main() {
    try {
        const std::vector<Case> cases{
            {"one family with one queue", {family(Graphics | Sparse, 1)}, true, Own},
            {"a second family binds", {family(Graphics | Sparse, 1), family(VK_QUEUE_TRANSFER_BIT | Sparse, 1)}, true, 1},
            {"only the second family binds", {family(Graphics, 1), family(VK_QUEUE_TRANSFER_BIT | Sparse, 2)}, true, 1},
            {"sparse-only family preferred", {family(Graphics | Sparse, 16), family(VK_QUEUE_TRANSFER_BIT | Sparse, 2), family(Sparse, 1)}, true, 2},
            {"a family without queues", {family(Graphics | Sparse, 1), family(Sparse, 0)}, true, Own},
            {"no queue binds", {family(Graphics, 1), family(VK_QUEUE_TRANSFER_BIT, 1)}, false, Own},
        };
        for (const auto& test : cases) check(test);
        const std::vector<WindowCase> windowCases{
            {"one queue with a window", {family(Graphics | Sparse, 1)}, 1, false, 0, Own},
            {"two queues with a window", {family(Graphics, 2)}, 2, true, 1, Own},
            {"three queues with a window, a second family binds", {family(Graphics | Sparse, 3), family(VK_QUEUE_TRANSFER_BIT | Sparse, 1)}, 2, true, 1, 1},
            {"sparse-only family preferred, with a window", {family(Graphics | Sparse, 16), family(VK_QUEUE_TRANSFER_BIT | Sparse, 2), family(Sparse, 1)}, 2, true, 1, 2},
        };
        for (const auto& test : windowCases) check(test);
        std::puts("device queue plan tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
