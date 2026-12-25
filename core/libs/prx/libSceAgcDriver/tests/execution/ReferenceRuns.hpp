#ifndef ANYPS5_TESTS_REFERENCERUNS_HPP
#define ANYPS5_TESTS_REFERENCERUNS_HPP

#include "prx/libSceAgcDriver/Execution/include/MslReference.hpp"
#include "VulkanTestDevice.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <span>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace ReferenceRuns {

struct Directory {
    std::string path;
    Directory() {
        auto name = (std::filesystem::temp_directory_path() / "anyps5-reference-XXXXXX").string();
        AgcDriver::Graphics::Require(mkdtemp(name.data()) != nullptr, "no temporary directory");
        path = name;
    }
    ~Directory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

struct Outcome {
    int code = 1;
    std::string text;
};

inline Outcome Run(const char* self, const std::string& mode, const std::string& path) {
    const auto output = path + "." + mode + ".txt";
    std::array<std::string, 3> words{self, mode, path};
    std::array<char*, 4> arguments{words[0].data(), words[1].data(), words[2].data(), nullptr};
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, output.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    pid_t child = 0;
    const auto error = posix_spawn(&child, self, &actions, nullptr, arguments.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    AgcDriver::Graphics::Require(error == 0, "the test cannot start itself");
    int status = 0;
    AgcDriver::Graphics::Require(waitpid(child, &status, 0) == child, "the test's child is lost");
    std::ifstream file(output);
    Outcome outcome{WIFEXITED(status) ? WEXITSTATUS(status) : 1, std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>())};
    std::cerr << "--- " << mode << '\n' << outcome.text;
    AgcDriver::Graphics::Require(outcome.code == 0 || outcome.code == VulkanTestSkipped, "the " + mode + " run failed");
    return outcome;
}

inline void Expect(const Outcome& outcome, const std::string& part) {
    AgcDriver::Graphics::Require((outcome.text.find(part) != std::string::npos), "a check did not report \"" + part + "\"");
}

struct Result {
    std::uint64_t bytes = 0;
    std::string hash;
    std::string records;
    std::uint64_t kept = 0;
};

struct Entry {
    std::string order = "fixed";
    std::string before = "0";
    std::vector<Result> results;
};

using Entries = std::map<std::string, Entry>;

inline std::string Hex(std::uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
    return text;
}

inline void Write(const std::string& path, const std::string& gpu, const Entries& entries, std::span<const std::byte> kept = {}) {
    std::ofstream file(path);
    file << AgcDriver::Metal::ReferenceHeader(gpu);
    for (const auto& [name, entry] : entries) {
        file << name << ' ' << entry.order << " program 0 modules - before " << entry.before << " kept ";
        if (entry.order == "fixed") {
            file << '-';
        } else {
            file << 0;
            for (const auto& result : entry.results) file << '+' << result.kept;
        }
        file << " results";
        for (const auto& result : entry.results) file << ' ' << result.bytes << ':' << result.hash << ':' << result.hash << result.records;
        file << '\n';
    }
    std::ofstream bytes(path + ".kept", std::ios::binary);
    bytes.write(reinterpret_cast<const char*>(kept.data()), static_cast<std::streamsize>(kept.size()));
    file.close();
    bytes.close();
    AgcDriver::Graphics::Require(file.good() && bytes.good(), "the record cannot be written");
}

inline Entry Read(const Outcome& outcome, const std::string& name) {
    const std::string marker = "it writes other targets than in the record: before ";
    std::istringstream lines(outcome.text);
    for (std::string line; std::getline(lines, line);) {
        const auto at = line.find(marker);
        if (!line.starts_with("[msl-reference] " + name + ',') || at == std::string::npos) continue;
        std::istringstream words(line.substr(at + marker.size()));
        Entry entry;
        std::string word;
        words >> entry.before >> word;
        while (words >> word) entry.results.push_back({std::stoull(word), word.substr(word.find(':') + 1u), {}, 0u});
        AgcDriver::Graphics::Require(!entry.results.empty(), "the check names no target of " + name);
        return entry;
    }
    AgcDriver::Graphics::Require(false, "the check does not say what " + name + " wrote");
    return {};
}

}

#endif
