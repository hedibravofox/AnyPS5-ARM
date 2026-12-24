#ifndef ANYPS5_TESTS_REFERENCERUNS_HPP
#define ANYPS5_TESTS_REFERENCERUNS_HPP

#include "VulkanTestDevice.hpp"
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <system_error>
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

}

#endif
