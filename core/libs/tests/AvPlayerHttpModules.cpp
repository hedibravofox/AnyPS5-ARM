#include <array>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <dlfcn.h>

namespace {

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Import {
    const char* name;
    const char* nid;
};

constexpr std::array<Import, 8> imports{{
    {"Aps5HttpClient_Create", "Xa86mkDT770"},
    {"Aps5HttpClient_Destroy", "FcAd67QjrVw"},
    {"Aps5HttpClient_Open", "T+Un3eukNLs"},
    {"Aps5HttpClient_Read", "mh7PrvIiVtk"},
    {"Aps5HttpClient_Seek", "WN6ypk6qEnU"},
    {"Aps5HttpClient_GetSize", "T8if7aGBDYs"},
    {"Aps5HttpClient_Start", "7EfcZqAehgI"},
    {"Aps5HttpClient_Stop", "M3Qx8MdigHk"}
}};

std::string Utf8(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}


}

int main(int argc, char** argv) {
    try {
        Require(argc == 3, "expected module directory and AvPlayer module name");
        const auto directory = std::filesystem::canonical(std::filesystem::path(reinterpret_cast<const char8_t*>(argv[1])));
        const auto player = directory / std::filesystem::path(reinterpret_cast<const char8_t*>(argv[2]));
        const auto expected = std::filesystem::canonical(directory / "libSceHttp.prx");
        const auto consumer = dlopen(player.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!consumer) throw std::runtime_error(dlerror());
        const auto provider = dlopen(expected.c_str(), RTLD_NOW | RTLD_NOLOAD);
        Require(provider != nullptr, "AvPlayer did not load libSceHttp as a dependency");
        for (const auto& entry : imports) {
            const auto address = dlsym(consumer, entry.nid);
            Require(address != nullptr && address == dlsym(provider, entry.nid), "AvPlayer HTTP helper lookup failed");
            Dl_info owner{};
            Require(dladdr(address, &owner) != 0 && owner.dli_fname != nullptr, "HTTP helper owner lookup failed");
            Require(std::filesystem::canonical(owner.dli_fname) == expected, "HTTP helper resolved outside libSceHttp");
            std::printf("HTTP provider %s %s %s\n", entry.name, entry.nid, Utf8(expected).c_str());
        }
        std::printf("patched %s imports all HTTP helpers from libSceHttp\n", argv[2]);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "patched HTTP modules: %s\n", error.what());
        return 1;
    }
}
