#include <cstdio>
#include <filesystem>

#include <dlfcn.h>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <patched libraries directory>\n", argv[0]);
        return 2;
    }
    int loaded = 0;
    int failed = 0;
    for (const auto& entry : std::filesystem::directory_iterator(argv[1])) {
        if (entry.path().extension() != ".prx") continue;
        if (dlopen(entry.path().c_str(), RTLD_NOW | RTLD_LOCAL) != nullptr) {
            ++loaded;
            continue;
        }
        std::fprintf(stderr, "%s\n", dlerror());
        ++failed;
    }
    std::printf("%d patched libraries loaded, %d failed\n", loaded, failed);
    return loaded > 0 && failed == 0 ? 0 : 1;
}
