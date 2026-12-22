#include <nid/BinaryPatcherFactory.hpp>
#include <nid/ExportExclusions.hpp>
#include <nid/NativePath.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>
#ifdef __APPLE__
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>

extern char** environ;
#endif

namespace {

constexpr int kReplaceAttempts = 20;
constexpr std::chrono::milliseconds kReplaceDelay{250};

std::vector<std::uint8_t> _readFile(const std::string& path) {
    std::ifstream f(Nid::Internal::NativePath(path), std::ios::binary);
    if (!f) throw std::runtime_error("cannot open: " + path);
    return {std::istreambuf_iterator<char>(f), {}};
}

void _writeFile(const std::string& path, const std::vector<std::uint8_t>& data) {
    const std::filesystem::path target = Nid::Internal::NativePath(path);
    const auto permissions = std::filesystem::status(target).permissions();
    std::filesystem::path pending = target;
    pending += ".patching";
    std::error_code discarded;
    {
        std::ofstream f(pending, std::ios::binary);
        if (!f) throw std::runtime_error("cannot write: " + path);
        f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        f.close();
        if (!f) {
            std::filesystem::remove(pending, discarded);
            throw std::runtime_error("cannot write: " + path);
        }
    }
    std::error_code permissionError;
    std::filesystem::permissions(pending, permissions, permissionError);
    if (permissionError) {
        std::filesystem::remove(pending, discarded);
        throw std::runtime_error("cannot preserve permissions: " + path + ": " + permissionError.message());
    }
    std::error_code renamed;
    for (int attempt = 1; attempt <= kReplaceAttempts; ++attempt) {
        std::filesystem::rename(pending, target, renamed);
        if (!renamed || attempt == kReplaceAttempts) break;
        std::this_thread::sleep_for(kReplaceDelay);
    }
    if (renamed) {
        std::filesystem::remove(pending, discarded);
        throw std::runtime_error("cannot write: " + path + ": " + renamed.message());
    }
}

#ifdef __APPLE__
constexpr bool kCanSign = true;

void _signAdHoc(const std::string& path) {
    const std::string native = Nid::Internal::NativePath(path).string();
    char* arguments[] = {const_cast<char*>("codesign"), const_cast<char*>("--force"), const_cast<char*>("--sign"), const_cast<char*>("-"), const_cast<char*>(native.c_str()), nullptr};
    pid_t child = 0;
    if (posix_spawnp(&child, "codesign", nullptr, nullptr, arguments, environ) != 0) throw std::runtime_error("cannot run codesign");
    int status = 0;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) throw std::runtime_error("cannot wait for codesign");
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) throw std::runtime_error("codesign could not sign the patched image");
}
#else
constexpr bool kCanSign = false;

void _signAdHoc(const std::string&) {}
#endif

}

int Run(int argc, char* argv[]) {
    if (argc < 3) {
        std::cerr << "Usage: nid_patcher <library_name> [--preserve-exports <unpatched-library> | --preserve-export-list <export-list>] <file> [file2 ...]\n"
                     "       nid_patcher --exec [--only-sce] [--preserve-exports <unpatched-library> | --preserve-export-list <export-list>] <file> [file2 ...]\n"
                     "       nid_patcher --write-export-list <unpatched-library> <export-list>\n";
        return 1;
    }

    if (std::string(argv[1]) == "--write-export-list") {
        if (argc != 4) {
            std::cerr << "FAIL: --write-export-list requires a reference library and an export list\n";
            return 2;
        }
        try {
            std::cout << (Nid::WriteExportList(argv[2], argv[3]) ? "WROTE: " : "UNCHANGED: ") << argv[3] << "\n";
        } catch (const std::exception& e) {
            std::cerr << "FAIL: " << argv[3] << ": " << e.what() << "\n";
            return 2;
        }
        return 0;
    }

    Nid::PatchOptions options;
    options.executable = std::string(argv[1]) == "--exec";
    const std::string libraryName = options.executable ? "" : argv[1];
    std::unordered_set<std::string> excludedExports;
    std::vector<std::string> paths;
    try {
        if (!options.executable && libraryName.starts_with("--")) throw std::runtime_error("unknown option: " + libraryName);
        bool hasReference = false;
        for (int i = 2; i < argc; ++i) {
            const std::string argument = argv[i];
            if (argument == "--only-sce") {
                if (!options.executable || options.onlySce) throw std::runtime_error("--only-sce requires --exec and may appear once");
                options.onlySce = true;
            } else if (argument == "--preserve-exports" || argument == "--preserve-export-list") {
                if (hasReference || i + 1 == argc) throw std::runtime_error(argument + " requires exactly one reference");
                hasReference = true;
                excludedExports = argument == "--preserve-exports" ? Nid::ReadExportExclusions(argv[++i]) : Nid::ReadExportList(argv[++i]);
            } else {
                if (argument.starts_with("--")) throw std::runtime_error("unknown option: " + argument);
                paths.push_back(argument);
            }
        }
        if (paths.empty()) throw std::runtime_error("no files to patch");
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 2;
    }

    for (const std::string& path : paths) {
        try {
            auto binary = _readFile(path);
            const auto patcher = Nid::MakePatcher(binary);
            const bool resign = patcher->RemoveSignature(binary);
            if (resign && !kCanSign) throw std::runtime_error("re-signing a Mach-O image needs macOS's codesign");
            patcher->PatchNids(binary, libraryName, excludedExports, options);
            _writeFile(path, binary);
            if (resign) _signAdHoc(path);
            std::cout << "OK: " << path << "\n";
        } catch (const std::exception& e) {
            std::cerr << "FAIL: " << path << ": " << e.what() << "\n";
            return 2;
        }
    }

    return 0;
}

int main(int argc, char* argv[]) {
    return Run(argc, argv);
}
