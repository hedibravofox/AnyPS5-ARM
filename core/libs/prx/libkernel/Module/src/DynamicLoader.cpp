#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libkernel/Module/ModuleArgs.hpp"
#include <nid/NidCompute.hpp>
#include <algorithm>
#include <condition_variable>
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <limits>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <stdexcept>
#include <system_error>
#include <vector>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <mach-o/loader.h>
#include "prx/libc/include/HostThreadLocal.hpp"


namespace {
struct LoaderErrorTag;
std::string& LoaderError() {
    return HostThreadLocal<std::string, LoaderErrorTag>();
}
thread_local bool pendingError = false;
void Error(const char* message) {
    LoaderError() = message;
    pendingError = true;
}
struct ModulePaths {
    std::filesystem::path source;
    std::filesystem::path resolved;
};

ModulePaths ResolveModulePaths(const char* path) {
    ModulePaths paths{ResolvePath_nid_no_patch(path)};
    paths.resolved = RelinkedModulePath_nid_no_patch(paths.source);
    std::error_code error;
    if (std::filesystem::is_regular_file(paths.resolved, error) || std::string_view(path).find_first_of("/\\") != std::string_view::npos) return paths;
    try {
        ModulePaths app{ResolvePath_nid_no_patch(("/app0/" + std::string(path)).c_str())};
        app.resolved = RelinkedModulePath_nid_no_patch(app.source);
        return std::filesystem::is_regular_file(app.resolved, error) ? app : paths;
    } catch (const std::filesystem::filesystem_error&) {
        return paths;
    }
}

void LoadFailure(const std::filesystem::path& source, const std::filesystem::path& resolved, const std::string& reason) {
    std::error_code status;
    const auto message = resolved == source && std::filesystem::is_regular_file(source, status)
        ? "dlopen: " + source.string() + " was not relinked: no " + source.filename().string() + ".guest.prx was found (" + reason +
            "); relink its directory with the relinker's --module-dir <dir> option"
        : "dlopen: cannot load " + resolved.string() + " (" + reason + ")";
    Error(message.c_str());
    static std::mutex reportedLock;
    static std::set<std::filesystem::path> reported;
    std::lock_guard lock(reportedLock);
    if (reported.insert(resolved).second) std::fprintf(stderr, "[module] %s\n", message.c_str());
}

void NotLoaded(const std::filesystem::path& resolved) {
    std::error_code status;
    if (!std::filesystem::is_regular_file(resolved, status)) Error(("dlopen: " + resolved.string() + " was not found").c_str());
}
struct Module {
    void* native = nullptr;
    bool owned = true;
    bool global = false;
    const void* image = nullptr;
    const void* loadBias = nullptr;
    ~Module() {
        if (owned && native) {
            ::dlclose(native);
        }
    }
};
std::mutex modulesMutex;
std::map<std::uintptr_t, std::shared_ptr<Module>> modules;
std::uintptr_t nextHandle = 0x20000000;
std::map<const void*, std::uintptr_t> imageIds;
std::set<const void*> residentImages;
void* Symbol(Module& module, const char* name) {
    return ::dlsym(module.native, name);
}
bool FromGuestModule(void* address) {
    Dl_info info{};
    if (address == nullptr || !::dladdr(address, &info) || info.dli_fname == nullptr || info.dli_fbase == nullptr) return false;
    if (static_cast<const mach_header_64*>(info.dli_fbase)->filetype == MH_EXECUTE) return true;
    const std::string path(info.dli_fname);
    return path.ends_with(".prx");
}

void FindImage(Module& module, bool mainProgram) {
    for (std::uint32_t index = 0; index < _dyld_image_count() && module.image == nullptr; ++index) {
        const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(index));
        if (header == nullptr) continue;
        if (mainProgram) {
            if (header->filetype == MH_EXECUTE) module.image = header;
            continue;
        }
        void* loaded = ::dlopen(_dyld_get_image_name(index), RTLD_LAZY | RTLD_NOLOAD);
        if (loaded == nullptr) continue;
        if (loaded == module.native) module.image = header;
        ::dlclose(loaded);
    }
    module.loadBias = module.image;
    unsigned long size = 0;
    const auto* meta = module.image ? getsectiondata(static_cast<const mach_header_64*>(module.image), "__APS5DATA", "__meta", &size) : nullptr;
    std::uint64_t version = 0;
    if (meta != nullptr && size >= 0x60 && (std::memcpy(&version, meta, sizeof(version)), version == 2)) {
        std::uint64_t loadBias = 0;
        std::memcpy(&loadBias, meta + 0x08, sizeof(loadBias));
        module.loadBias = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(loadBias));
    }
}

bool HiddenImage(const void* image) {
    if (image == nullptr || static_cast<const mach_header_64*>(image)->filetype == MH_EXECUTE) return false;
    bool local = false;
    for (const auto& [key, module] : modules) {
        if (module->image != image) continue;
        if (module->global) return false;
        local = true;
    }
    return local;
}

void* DefaultScopeSymbol(const char* symbolName) {
    auto* result = ::dlsym(RTLD_DEFAULT, symbolName);
    if (!FromGuestModule(result)) return nullptr;
    Dl_info info{};
    if (!::dladdr(result, &info) || info.dli_fbase == nullptr) return result;
    std::lock_guard lock(modulesMutex);
    return HiddenImage(info.dli_fbase) ? nullptr : result;
}

struct TranslatedModules {
    int (*find)(const char*);
    bool (*started)(int);
    int (*start)(int, std::size_t, const void*);
};

const TranslatedModules* TranslatedModulesRuntime() {
#if defined(__aarch64__)
    static const TranslatedModules runtime{
        reinterpret_cast<int (*)(const char*)>(::dlsym(RTLD_DEFAULT, "aps5_guest_module_find")),
        reinterpret_cast<bool (*)(int)>(::dlsym(RTLD_DEFAULT, "aps5_guest_module_started")),
        reinterpret_cast<int (*)(int, std::size_t, const void*)>(::dlsym(RTLD_DEFAULT, "aps5_guest_module_start"))};
    return runtime.find != nullptr && runtime.started != nullptr && runtime.start != nullptr ? &runtime : nullptr;
#else
    return nullptr;
#endif
}

int FindTranslatedModule(std::string_view path, const ModulePaths& paths) {
    constexpr std::string_view hostLibraries = "libs/";
    const auto* runtime = TranslatedModulesRuntime();
    if (runtime == nullptr || path.starts_with(hostLibraries)) return -1;
    std::error_code error;
    if (!std::filesystem::is_regular_file(paths.source, error) && !std::filesystem::is_regular_file(paths.resolved, error)) return -1;
    return runtime->find(paths.source.filename().c_str());
}

void* FindSymbol(Module& module, const char* name) {
    if (auto* symbol = Symbol(module, name)) return symbol;
    const auto nid = Nid::ComputeNid(name, "");
    if (auto* symbol = Symbol(module, nid.c_str())) return symbol;
    constexpr char guestSuffix[] = "#guest";
    if (auto* symbol = Symbol(module, (std::string(name) + guestSuffix).c_str())) return symbol;
    return Symbol(module, (nid + guestSuffix).c_str());
}
}

extern "C" {
char* APS5_VABI dlerror_nid_postfix() {
    if (!pendingError) return nullptr;
    pendingError = false;
    return LoaderError().data();
}

void* APS5_VABI dlopen_nid_postfix(const char* path, int flags) {
    if ((flags & ~0x3103) || (flags & 3) == 0 || (flags & 3) == 3) {
        Error("dlopen: unsupported flags"); return nullptr;
    }
    const bool noDelete = (flags & 0x1000) != 0;
    const bool noLoad = (flags & 0x2000) != 0;
    try {
        auto module = std::make_shared<Module>();
        module->global = (flags & 0x100) != 0 || !path;
        const auto paths = path ? ResolveModulePaths(path) : ModulePaths{};
        const auto& [source, resolved] = paths;
        const int translated = path ? FindTranslatedModule(path, paths) : -1;
        if (translated >= 0 && noLoad && !TranslatedModulesRuntime()->started(translated)) {
            Error(("dlopen: " + source.string() + " is not loaded").c_str());
            return nullptr;
        }
        const bool ownImage = path != nullptr && translated < 0;
        const int nativeFlags = ((flags & 3) == 1 ? RTLD_LAZY : RTLD_NOW) | (noDelete ? RTLD_NODELETE : 0) | (noLoad ? RTLD_NOLOAD : 0) |
            RTLD_GLOBAL;
        module->native = ::dlopen(ownImage ? resolved.c_str() : nullptr, nativeFlags);
        if (!module->native) {
            if (path && noLoad) NotLoaded(resolved);
            else if (path) LoadFailure(source, resolved, ::dlerror()); else Error(::dlerror());
            return nullptr;
        }
        module->owned = ownImage;
        if (translated >= 0) {
            const auto pending = *static_cast<const PendingModuleArgs*>(__aps5_get_pending_module_args_nid_no_patch());
            __aps5_set_module_init_result_nid_no_patch(TranslatedModulesRuntime()->start(translated, pending.args, pending.argp));
        }
        if (ownImage && noDelete) static_cast<void>(::dlopen(resolved.c_str(), RTLD_NOLOAD | RTLD_NOW | RTLD_GLOBAL));
        FindImage(*module, !ownImage);
        std::lock_guard lock(modulesMutex);
        const auto handle = nextHandle++;
        modules.emplace(handle, module);
        if (noDelete && module->owned) residentImages.insert(module->native);
        return reinterpret_cast<void*>(handle);
    } catch (const std::exception& error) { Error(error.what()); return nullptr; }
}
void* APS5_VABI dlsym_nid_postfix(void* handle, const char* guestName) {
    std::string copied;
    if (guestName && CopyGuestString_nid_no_patch(guestName, 65536, copied) != 0) { Error("dlsym: unreadable symbol name"); return nullptr; }
    const char* const name = guestName ? copied.c_str() : nullptr;
    if (!name || !*name) { Error("dlsym: empty symbol name"); return nullptr; }
    try {
        std::vector<std::shared_ptr<Module>> search;
        bool defaultScope = handle == nullptr || handle == reinterpret_cast<void*>(static_cast<std::intptr_t>(-2));
        {
            std::lock_guard lock(modulesMutex);
            if (!defaultScope) {
                auto found = modules.find(reinterpret_cast<std::uintptr_t>(handle));
                defaultScope = found != modules.end() && found->second->image != nullptr &&
                    static_cast<const mach_header_64*>(found->second->image)->filetype == MH_EXECUTE;
            }
            if (defaultScope) {
                for (const auto& [key, module] : modules) if (module->global) search.push_back(module);
            } else {
                auto found = modules.find(reinterpret_cast<std::uintptr_t>(handle));
                if (found == modules.end()) { Error("dlsym: invalid or unsupported module handle"); return nullptr; }
                search.push_back(found->second);
            }
        }
        for (const auto& module : search) if (auto* result = FindSymbol(*module, name)) return result;
        if (defaultScope) {
            if (auto* result = DefaultScopeSymbol(name)) return result;
            const auto nid = Nid::ComputeNid(name, "");
            if (auto* result = DefaultScopeSymbol(nid.c_str())) return result;
            if (auto* result = DefaultScopeSymbol((std::string(name) + "#guest").c_str())) return result;
            if (auto* result = DefaultScopeSymbol((nid + "#guest").c_str())) return result;
        }
        Error("dlsym: symbol not found in supported module scope");
        return nullptr;
    } catch (const std::exception& error) { Error(error.what()); return nullptr; }
}
int APS5_VABI dlclose_nid_postfix(void* handle) {
    const auto key = reinterpret_cast<std::uintptr_t>(handle);
    std::shared_ptr<Module> module;
    bool lastReference = true;
    {
        std::lock_guard lock(modulesMutex);
        auto found = modules.find(key);
        if (found == modules.end()) { Error("dlclose: invalid module handle"); return -1; }
        module = found->second;
        lastReference = !residentImages.contains(module->native);
        for (const auto& [other, entry] : modules) {
            if (other != key && entry->native == module->native) lastReference = false;
        }
    }
    if (module->owned && module->native && lastReference) {
        GuestAllocations::Mutation mutation;
        mutation.UnregisterImage(module->loadBias);
    }
    {
        std::lock_guard lock(modulesMutex);
        auto found = modules.find(key);
        if (found == modules.end()) { Error("dlclose: invalid module handle"); return -1; }
        modules.erase(found);
    }
    // Unload outside the registry lock: module destructors may call loader APIs.
    module.reset();
    return 0;
}
std::int32_t ModuleIdForImage_nid_no_patch(const void* native) {
    std::lock_guard lock(modulesMutex);
    for (const auto& [handle, module] : modules) {
        if (module->native == native) return static_cast<std::int32_t>(handle);
    }
    const auto [found, inserted] = imageIds.emplace(native, nextHandle);
    if (inserted) ++nextHandle;
    return static_cast<std::int32_t>(found->second);
}
}
