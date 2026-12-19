#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <sys/mman.h>
#include <unistd.h>

static void Require(bool value) { if (!value) std::abort(); }

static const char* UnreadablePage() {
    void* page = mmap(nullptr, static_cast<std::size_t>(sysconf(_SC_PAGESIZE)), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(page != MAP_FAILED);
    return static_cast<const char*>(page);
}

int main() {
    const auto name = "anyps5-access-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto directory = std::filesystem::current_path() / name;
    Require(std::filesystem::create_directory(directory));
    const auto file = directory / "sample.txt";
    { std::ofstream output(file); output << "sample"; }
    Require(chdir_nid_postfix(name.c_str()) == 0);
    *__error_nid_postfix() = 34;
    Require(access_nid_postfix("sample.txt", 0) == 0 && *__error_nid_postfix() == 34);
    Require(access_nid_postfix("sample.txt", 6) == 0);
    Require(access_nid_postfix(".", 7) == 0);
    Require(access_nid_postfix(("/" + name + "/sample.txt").c_str(), 4) == 0);
    AddPathAlias_nid_no_patch("access-alias", directory.string().c_str());
    Require(access_nid_postfix("/access-alias/sample.txt", 0) == 0);
    RemovePathAlias_nid_no_patch("access-alias");
    Require(access_nid_postfix("missing", 0) == -1 && *__error_nid_postfix() == 2);
    Require(access_nid_postfix("", 0) == -1 && *__error_nid_postfix() == 2);
    Require(access_nid_postfix(nullptr, 0) == -1 && *__error_nid_postfix() == 14);
    for (const char* unusable : {reinterpret_cast<const char*>(0x10), UnreadablePage()}) {
        *__error_nid_postfix() = 0;
        Require(access_nid_postfix(unusable, 0) == -1 && *__error_nid_postfix() == 14);
        *__error_nid_postfix() = 0;
        Require(access_nid_postfix(unusable, 8) == -1 && *__error_nid_postfix() == 22);
        *__error_nid_postfix() = 0;
        Require(remove_nid_postfix(unusable) == -1 && *__error_nid_postfix() == 14);
    }
    *__error_nid_postfix() = 0;
    Require(remove_nid_postfix(nullptr) == -1 && *__error_nid_postfix() == 14);
    const std::string tooLong(1024, 'a');
    *__error_nid_postfix() = 0;
    Require(access_nid_postfix(tooLong.c_str(), 0) == -1 && *__error_nid_postfix() == 63);
    *__error_nid_postfix() = 0;
    Require(remove_nid_postfix(tooLong.c_str()) == -1 && *__error_nid_postfix() == 63);
    Require(access_nid_postfix("sample.txt", 8) == -1 && *__error_nid_postfix() == 22);
    Require(access_nid_postfix("sample.txt", -1) == -1 && *__error_nid_postfix() == 22);
    Require(access_nid_postfix(nullptr, 8) == -1 && *__error_nid_postfix() == 22);
    Require(access_nid_postfix(nullptr, -1) == -1 && *__error_nid_postfix() == 22);
    Require(access_nid_postfix("", 8) == -1 && *__error_nid_postfix() == 22);
    Require(access_nid_postfix("", -1) == -1 && *__error_nid_postfix() == 22);
    std::filesystem::permissions(file, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
    Require(access_nid_postfix("sample.txt", 1) == -1 && *__error_nid_postfix() == 13);
    std::filesystem::permissions(file, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
    Require(access_nid_postfix("sample.txt", 1) == 0);
    const auto dangling = directory / "dangling.link";
    const auto pointing = directory / "sample.link";
    const auto loop = directory / "loop.link";
    std::error_code linkError;
    std::filesystem::create_symlink("missing.bin", dangling, linkError);
    if (!linkError) std::filesystem::create_symlink("sample.txt", pointing, linkError);
    if (!linkError) std::filesystem::create_symlink("loop.link", loop, linkError);
    const bool linked = !linkError;
    if (linked) {
        Require(access_nid_postfix("dangling.link", 0) == -1 && *__error_nid_postfix() == 2);
        Require(access_nid_postfix("dangling.link", 4) == -1 && *__error_nid_postfix() == 2);
        Require(access_nid_postfix("loop.link", 0) == -1 && *__error_nid_postfix() == 62);
        Require(access_nid_postfix("sample.link", 6) == 0);
    } else {
        std::fprintf(stderr, "symbolic links unavailable: the access link cases not tested\n");
    }
    std::filesystem::remove(dangling, linkError);
    std::filesystem::remove(pointing, linkError);
    std::filesystem::remove(loop, linkError);
    Require(chdir_nid_postfix("/") == 0);
    std::filesystem::remove(file);
    std::filesystem::remove(directory);
}
