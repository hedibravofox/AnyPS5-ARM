#pragma once

#include <filesystem>
#include <stdexcept>

inline std::filesystem::path ArgumentPath([[maybe_unused]] char** argv, int index) {
    return argv[index];
}
