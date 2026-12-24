#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <thread>

namespace AgcDriver::Metal {

static LoopGuardReport ReadReport(id<MTLBuffer> buffer) {
    auto* words = static_cast<std::uint32_t*>(buffer.contents);
    const auto word = [&](std::size_t index) { return std::atomic_ref(words[index]).load(std::memory_order_acquire); };
    LoopGuardReport report;
    report.written = word(4);
    report.stopped = word(0);
    report.mostRounds = word(1);
    report.program = word(2);
    report.loop = word(3);
    return report;
}

void LoopGuard::Open(Device& device) {
    if (rounds == 0) return;
    report = [device.metal newBufferWithLength:16384 options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
    if (report == nil) throw std::runtime_error("Metal loop guard: cannot allocate its report");
    std::memset(report.contents, 0, report.length);
    device.MakeResident(report);
}

std::string LoopGuard::Guard(const std::string& source, const std::string& name) {
    std::lock_guard lock(mutex);
    if (const auto found = guarded.find(source); found != guarded.end()) return found->second;
    auto made = GuardLoops(source, rounds, report.gpuAddress, static_cast<std::uint32_t>(programs.size()));
    if (!made.lines.empty()) programs.push_back({name, std::move(made.lines)});
    return guarded.emplace(source, std::move(made.text)).first->second;
}

std::string LoopGuard::Message() {
    auto found = ReadReport(report);
    for (std::uint32_t waited = 0; found.written == 0 && waited < 1000; ++waited) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        found = ReadReport(report);
    }
    std::lock_guard lock(mutex);
    std::string where = "a program that did not name itself";
    if (found.written != 0 && found.program < programs.size()) {
        const auto& program = programs[found.program];
        where = program.name + ", loop " + std::to_string(found.loop) + (found.loop < program.lines.size() ? " at line " + std::to_string(program.lines[found.loop]) + " of its Metal text" : "");
    }
    return "Metal loop guard: a shader loop passed the limit of " + std::to_string(rounds) + " rounds (APS5_METAL_LOOP_GUARD) and was given up: " + where + ". This is the limit, not a compared value; all results after it are void";
}

bool LoopGuard::Stopped() {
    if (rounds == 0 || ReadReport(report).stopped == 0) return false;
    if (raised.exchange(true)) return true;
    const auto message = Message();
    std::fprintf(stderr, "[loop-guard] %s\n", message.c_str());
    throw std::runtime_error(message);
}

void LoopGuard::Close() {
    if (rounds == 0) return;
    const auto found = ReadReport(report);
    if (found.stopped != 0 && !raised.exchange(true)) {
        std::fprintf(stderr, "[loop-guard] %s\n", Message().c_str());
        std::terminate();
    }
    if (found.stopped == 0 && found.mostRounds >= rounds / 4u) std::fprintf(stderr, "[loop-guard] a thread used at least %u of the %u rounds allowed\n", found.mostRounds, rounds);
}

}
