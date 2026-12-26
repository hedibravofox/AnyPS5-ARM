#include "prx/libSceAgcDriver/Execution/include/MetalSubmit.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalTestHooks.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace AgcDriver::Metal {

std::uint64_t SubmitProgress::Take() {
    std::lock_guard lock(mutex);
    return ++submitted;
}

void SubmitProgress::Land(std::uint64_t serial) {
    {
        std::lock_guard lock(mutex);
        early.insert(serial);
        while (!early.empty() && *early.begin() == reached + 1) {
            early.erase(early.begin());
            ++reached;
        }
    }
    changed.notify_all();
}

void SubmitProgress::Fail(const std::string& reason) {
    {
        std::lock_guard lock(mutex);
        if (!failure) failure = reason;
    }
    changed.notify_all();
}

namespace {

QueueWait Finished(Queue& queue) {
    return queue.device->loopGuard.Stopped() ? QueueWait::Lost : QueueWait::Reached;
}

}

QueueSerial LastSubmitted(VkQueue queue) {
    if (QueueSerial serial; Hooked<&TestHooks::lastSubmitted>(queue, serial)) return serial;
    auto& progress = *As<Queue>(queue)->progress;
    std::lock_guard lock(progress.mutex);
    return {progress.submitted};
}

QueueSerial ReachedSerial(VkQueue queue) {
    if (QueueSerial serial; Hooked<&TestHooks::reachedSerial>(queue, serial)) return serial;
    auto& progress = *As<Queue>(queue)->progress;
    std::lock_guard lock(progress.mutex);
    return {progress.reached};
}

QueueWait WatchSerial(VkQueue queue, QueueSerial serial, std::uint64_t timeout) {
    if (auto outcome = QueueWait::Lost; Hooked<&TestHooks::watchSerial>(queue, serial, timeout, outcome) || Hooked<&TestHooks::waitForSerial>(queue, serial, timeout, outcome)) return outcome;
    constexpr auto Slice = std::chrono::milliseconds(100);
    auto& owner = *As<Queue>(queue);
    auto& progress = *owner.progress;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(std::min<std::uint64_t>(timeout, 1ull << 62u));
    std::unique_lock lock(progress.mutex);
    if (serial.value > progress.submitted) throw std::invalid_argument("Metal submit queue: a wait for a serial that was not submitted");
    const auto lost = [&] { return progress.failure.has_value() || owner.flight->lost.load(); };
    while (progress.reached < serial.value) {
        if (lost()) return QueueWait::Lost;
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return QueueWait::TimedOut;
        progress.changed.wait_until(lock, std::min(deadline, now + Slice), [&] { return progress.reached >= serial.value || lost(); });
    }
    return QueueWait::Reached;
}

QueueWait WaitForSerial(VkQueue queue, QueueSerial serial, std::uint64_t timeout) {
    if (auto outcome = QueueWait::Lost; Hooked<&TestHooks::waitForSerial>(queue, serial, timeout, outcome)) return outcome;
    const auto outcome = WatchSerial(queue, serial, timeout);
    return outcome == QueueWait::Reached ? Finished(*As<Queue>(queue)) : outcome;
}

QueueWait WaitUntilIdle(VkQueue queue) {
    if (auto outcome = QueueWait::Lost; Hooked<&TestHooks::waitUntilIdle>(queue, outcome)) return outcome;
    auto& owner = *As<Queue>(queue);
    if (SettleQueue(owner) != VK_SUCCESS || QueueLost(queue)) return QueueWait::Lost;
    return Finished(owner);
}

bool QueueLost(VkQueue queue) {
    if (bool lost = false; Hooked<&TestHooks::queueLost>(queue, lost)) return lost;
    auto& owner = *As<Queue>(queue);
    std::lock_guard lock(owner.progress->mutex);
    return owner.progress->failure.has_value() || owner.flight->lost.load();
}

std::string QueueLossReason(VkQueue queue) {
    const bool lost = QueueLost(queue);
    if (ActiveTestHooks() != nullptr && ActiveTestHooks()->queueLost != nullptr) return lost ? "a test hook reports the queue as lost" : "";
    auto& owner = *As<Queue>(queue);
    if (!lost) return owner.device->loopGuard.raised.load() ? "the Metal loop guard gave up a shader loop earlier" : "";
    std::lock_guard lock(owner.progress->mutex);
    return owner.progress->failure.value_or("a command buffer outside the numbered submissions failed");
}

void ThrowLost(VkQueue queue, const std::string& during) {
    const auto reason = QueueLossReason(queue);
    throw std::runtime_error(during + ": the device is lost: " + (reason.empty() ? "no reason was reported" : reason));
}

}
