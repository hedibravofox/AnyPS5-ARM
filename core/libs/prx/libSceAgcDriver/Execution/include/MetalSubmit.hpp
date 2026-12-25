#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALSUBMIT_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALSUBMIT_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <compare>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <type_traits>

namespace AgcDriver::Metal {

struct QueueSerial {
    std::uint64_t value = 0;
    auto operator<=>(const QueueSerial&) const = default;
};

struct SubmitPoint {
    VkSemaphore semaphore = VK_NULL_HANDLE;
    std::uint64_t value = 0;
};

enum class QueueWait { Reached, TimedOut, Lost };

VkCommandBuffer MakeCommandList(VkDevice device);
void DestroyCommandList(VkCommandBuffer commands);

struct CommandListRelease {
    void operator()(VkCommandBuffer commands) const { DestroyCommandList(commands); }
};

using CommandList = std::unique_ptr<std::remove_pointer_t<VkCommandBuffer>, CommandListRelease>;

QueueSerial SubmitLists(VkQueue queue, std::span<const VkCommandBuffer> lists, std::span<const SubmitPoint> waits = {}, std::span<const SubmitPoint> signals = {});
QueueSerial LastSubmitted(VkQueue queue);
QueueSerial ReachedSerial(VkQueue queue);
QueueWait WaitForSerial(VkQueue queue, QueueSerial serial, std::uint64_t timeout);
QueueWait WatchSerial(VkQueue queue, QueueSerial serial, std::uint64_t timeout);
QueueWait WaitUntilIdle(VkQueue queue);
bool QueueLost(VkQueue queue);
std::string QueueLossReason(VkQueue queue);
[[noreturn]] void ThrowLost(VkQueue queue, const std::string& during);

}

#endif
