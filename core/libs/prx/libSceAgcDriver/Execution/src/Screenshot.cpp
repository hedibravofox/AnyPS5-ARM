#include "prx/libSceAgcDriver/Execution/include/Screenshot.hpp"
#include "Decoder/Png.hpp"
#include "SDL_filesystem.h"
#include "SDL_error.h"
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

namespace {

std::atomic<bool> requested{false};

std::filesystem::path directory() {
    const char* configured = std::getenv("ANYPS5_SCREENSHOTS");
    if (configured != nullptr && configured[0] != 0) return configured;
    const std::unique_ptr<char, decltype(&SDL_free)> basePath(SDL_GetBasePath(), SDL_free);
    if (!basePath) throw std::runtime_error(std::string("Screenshot: cannot locate the executable: ") + SDL_GetError());
    return std::filesystem::path(reinterpret_cast<const char8_t*>(basePath.get())) / "anyps5-screenshots";
}

bool triggered() {
    static const std::filesystem::path trigger = [] {
        const char* configured = std::getenv("APS5_SCREENSHOT_TRIGGER");
        return configured == nullptr ? std::filesystem::path{} : std::filesystem::path(configured);
    }();
    if (trigger.empty()) return false;
    std::error_code error;
    const auto status = std::filesystem::symlink_status(trigger, error);
    if (status.type() == std::filesystem::file_type::not_found && (!error || error == std::errc::no_such_file_or_directory)) return false;
    if (error) throw std::runtime_error("Screenshot: cannot inspect trigger file: " + error.message());
    if (!std::filesystem::is_regular_file(status)) throw std::runtime_error("Screenshot: trigger must be a regular file");
    const bool consumed = std::filesystem::remove(trigger, error);
    static std::atomic<bool> reported{false};
    if (error) {
        if (!reported.exchange(true)) std::fprintf(stderr, "[gpu] screenshot trigger cannot be consumed yet, trying again at the next frame: %s\n", error.message().c_str());
        return false;
    }
    reported.store(false);
    return consumed;
}

std::string localTimestamp() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    if (localtime_r(&now, &local) == nullptr) throw std::runtime_error("Screenshot: cannot read the local time");
    char text[32];
    if (std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local) == 0) throw std::runtime_error("Screenshot: cannot format the local time");
    return text;
}

int createExclusive(const std::filesystem::path& path) {
    return ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
}

bool writeAll(int descriptor, const std::uint8_t* data, std::size_t size) {
    while (size != 0) {
        const auto written = ::write(descriptor, data, size);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return false;
        data += written;
        size -= static_cast<std::size_t>(written);
    }
    return true;
}

bool closeFile(int descriptor) {
    return ::close(descriptor) == 0;
}

std::filesystem::path writeUnusedPng(const std::filesystem::path& folder, const std::string& stem, const std::vector<std::uint8_t>& png) {
    for (int index = 0; index < 1000; ++index) {
        const auto path = folder / (index == 0 ? stem + ".png" : stem + "-" + std::to_string(index) + ".png");
        const int descriptor = createExclusive(path);
        if (descriptor < 0) {
            if (errno == EEXIST) continue;
            throw std::runtime_error("Screenshot: cannot create output file");
        }
        const bool written = writeAll(descriptor, png.data(), png.size());
        const bool closed = closeFile(descriptor);
        if (written && closed) return path;
        std::error_code error;
        std::filesystem::remove(path, error);
        throw std::runtime_error("Screenshot: cannot write output file");
    }
    throw std::runtime_error("Screenshot: no unused file name for " + stem + " in " + folder.string());
}

}

void AgcDriver::Screenshot::Request() {
    requested.store(true);
}

bool AgcDriver::Screenshot::Take() {
    const bool manual = requested.exchange(false);
    const bool file = triggered();
    return manual || file;
}

std::filesystem::path AgcDriver::Screenshot::Write(std::string_view titleId, std::uint32_t width, std::uint32_t height, std::span<const std::byte> bgra) {
    if (titleId.empty()) throw std::invalid_argument("Screenshot: empty title ID");
    const auto pixelCount = static_cast<std::size_t>(width) * height;
    if (width == 0 || height == 0 || bgra.size() != pixelCount * 4) throw std::invalid_argument("Screenshot: invalid BGRA8 frame");
    std::vector<std::uint8_t> rgb(pixelCount * 3);
    for (std::size_t pixel = 0; pixel < pixelCount; ++pixel) {
        rgb[pixel * 3] = std::to_integer<std::uint8_t>(bgra[pixel * 4 + 2]);
        rgb[pixel * 3 + 1] = std::to_integer<std::uint8_t>(bgra[pixel * 4 + 1]);
        rgb[pixel * 3 + 2] = std::to_integer<std::uint8_t>(bgra[pixel * 4]);
    }
    const auto png = Decoder::Png::Encode(rgb, width, height, 3, {.compressionLevel = 1});
    const auto folder = directory();
    std::filesystem::create_directories(folder);
    return writeUnusedPng(folder, std::string(titleId) + "-" + localTimestamp(), png);
}
