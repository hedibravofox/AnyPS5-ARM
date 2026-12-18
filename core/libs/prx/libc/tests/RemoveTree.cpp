#include "prx/libc/include/RemoveTree.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace {

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "RemoveTree: %s\n", message);
    std::abort();
}

void WriteTestFile(const std::filesystem::path& path, const char* content) {
    std::ofstream output(path, std::ios::binary);
    output << content;
    Require(static_cast<bool>(output), "test file could not be written");
}

void VerifyRemoveTree(const std::filesystem::path& base) {
    const auto root = base / ("removetree-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directory(root), "test root could not be created");

    std::error_code ec;
    RemoveTree(root / "missing-entry", ec);
    Require(!ec, "RemoveTree failed on a missing path");

    const auto nested = root / "nested";
    const auto sub = nested / "sub";
    Require(std::filesystem::create_directories(sub), "nested directories could not be created");
    WriteTestFile(sub / "leaf.txt", "leaf");
    const std::filesystem::path nestedWithSep(nested.native() + std::filesystem::path::preferred_separator);
    RemoveTree(nestedWithSep, ec);
    Require(!ec, "RemoveTree failed on a nested directory with trailing separator");
    Require(!std::filesystem::exists(nested), "RemoveTree did not remove nested directory");


    RemoveTree(root, ec);
    Require(!ec && !std::filesystem::exists(root), "RemoveTree failed to clean up test root");
}

}

int main() {
    VerifyRemoveTree(std::filesystem::temp_directory_path());
    std::puts("libc RemoveTree tests passed");
    return EXIT_SUCCESS;
}
