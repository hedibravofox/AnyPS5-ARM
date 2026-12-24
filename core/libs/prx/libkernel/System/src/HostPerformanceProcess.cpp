#include "prx/libkernel/System/include/HostPerformance.hpp"
#include "prx/libc/include/Shutdown.hpp"
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

#include "prx/libkernel/System/include/MacActivity.hpp"

namespace HostPerformance {

namespace {

struct ProcessSession {
    std::unique_ptr<IBackend> Backend;
    Session Held;

    ProcessSession(Mode mode, std::unique_ptr<IBackend> backend)
        : Backend(std::move(backend)), Held(mode, *Backend, [](const std::string& line) { std::fprintf(stderr, "[host-performance] %s\n", line.c_str()); }) {}
};

ProcessSession* process = nullptr;

std::mutex& ProcessMutex() {
    static auto* mutex = new std::mutex();
    return *mutex;
}

void StopProcessSession() {
    ProcessSession* active = nullptr;
    {
        std::lock_guard<std::mutex> lock(ProcessMutex());
        active = process;
    }
    if (active != nullptr) active->Held.Stop();
}

}

std::unique_ptr<IBackend> CreateHostBackend() {
    return std::make_unique<MacActivity>();
}

Session* StartProcessSession(Mode mode, std::unique_ptr<IBackend> backend) {
    std::lock_guard<std::mutex> lock(ProcessMutex());
    if (process != nullptr) throw std::logic_error("host performance: the process session already exists");
    if (mode == Mode::Off) return nullptr;
    if (backend == nullptr) throw std::invalid_argument("host performance: backend is null");
    auto candidate = std::make_unique<ProcessSession>(mode, std::move(backend));
    if (candidate->Held.Start() == State::Active) {
        try {
            LibcRegisterShutdown_nid_postfix(StopProcessSession);
        } catch (...) {
            candidate->Held.Stop();
            throw;
        }
    }
    process = candidate.release();
    return &process->Held;
}

void StartFromEnvironment() {
    const Mode mode = ParseMode(std::getenv("APS5_GAME_MODE"));
    if (mode == Mode::Off) return;
    StartProcessSession(mode, CreateHostBackend());
}

}
