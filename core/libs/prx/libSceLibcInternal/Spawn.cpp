#include "prx/libc/include/Api.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "prx/libSceLibcInternal/include/Api.hpp"
#include "prx/libSceLibcInternal/include/Spawn.hpp"
#include "prx/libc/include/ChildProcesses.hpp"
#include "prx/libc/include/FilesystemError.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/HostExecutable.hpp"
#include "prx/libc/include/HostErrno.hpp"
#include "prx/libkernel/File/include/FileFlags.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <filesystem>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <signal.h>
#include <spawn.h>
#if defined(__linux__)
#include <unistd.h>
#elif defined(__APPLE__)
#include <crt_externs.h>
#include <mach-o/dyld.h>
#include <unistd.h>
#endif

#if defined(__linux__)
extern char** environ;
#endif

namespace {

constexpr int NoSuchFile = 2;
constexpr int BadDescriptor = 9;
constexpr int OutOfMemory = 12;
constexpr int Fault = 14;
constexpr int InvalidArgument = 22;
constexpr std::string_view DefaultSearchPath = "/sbin:/bin:/usr/sbin:/usr/bin:/usr/local/sbin:/usr/local/bin";
constexpr std::string_view ApplicationRoot = "/app0/";
constexpr std::string_view MainExecutable = "/app0/eboot.bin";
constexpr std::uint32_t SpawnFlagsImplemented = 0x33;
constexpr std::uint32_t SpawnFlagResetIds = 0x01;
constexpr std::uint32_t SpawnFlagSetGroup = 0x02;
constexpr std::uint32_t SpawnFlagSetSigDef = 0x10;
constexpr std::uint32_t SpawnFlagSetSigMask = 0x20;

struct ErrorGuard {
    int* slot = __error_nid_postfix();
    int guest = *slot;
    int host = errno;
    ~ErrorGuard() {
        *slot = guest;
        errno = host;
    }
};

template <typename T>
T LoadSpawnValue(const T* source, const char* function, const char* what) {
    T value{};
    if (!GuestCopyIn_nid_no_patch(&value, source, sizeof(T))) throw std::invalid_argument(std::string(function) + ": unreadable " + what);
    return value;
}

template <typename T>
void StoreSpawnValue(T* destination, const T& value, const char* function, const char* what) {
    if (!GuestCopyOut_nid_no_patch(destination, &value, sizeof(T))) throw std::invalid_argument(std::string(function) + ": unwritable " + what);
}

PosixSpawnAttributes& Attributes(PosixSpawnAttributes* const* attributes, const char* function) {
    if (attributes == nullptr) throw std::invalid_argument(std::string(function) + ": uninitialized attributes");
    auto* object = LoadSpawnValue(attributes, function, "attributes");
    if (object == nullptr) throw std::invalid_argument(std::string(function) + ": uninitialized attributes");
    return *object;
}

PosixSpawnFileActions& FileActions(PosixSpawnFileActions* const* actions, const char* function) {
    if (actions == nullptr) throw std::invalid_argument(std::string(function) + ": uninitialized file actions");
    auto* object = LoadSpawnValue(actions, function, "file actions");
    if (object == nullptr) throw std::invalid_argument(std::string(function) + ": uninitialized file actions");
    return *object;
}

int Append(PosixSpawnFileActions& actions, PosixSpawnFileAction action) {
    try {
        actions.actions.push_back(std::move(action));
    } catch (const std::bad_alloc&) {
        return OutOfMemory;
    }
    return 0;
}

bool GuestPathExists(const std::string& path) {
    std::filesystem::path native;
    if (ResolvePathError_nid_no_patch(path.c_str(), native) != 0) return false;
    std::error_code error;
    return std::filesystem::exists(native, error);
}

bool ProgramFound(std::string_view name, bool searchesPath, std::string& found) {
    if (name.empty()) return false;
    if (!searchesPath || name.find('/') != std::string_view::npos) {
        found = std::string(name);
        return GuestPathExists(found);
    }
    const char* variable = getenv_nid_postfix("PATH");
    std::string_view directories = variable != nullptr ? std::string_view(variable) : DefaultSearchPath;
    while (true) {
        const auto separator = directories.find(':');
        const auto directory = directories.substr(0, separator);
        found = (directory.empty() ? std::string(".") : std::string(directory)) + '/' + std::string(name);
        if (GuestPathExists(found)) return true;
        if (separator == std::string_view::npos) return false;
        directories.remove_prefix(separator + 1);
    }
}

std::filesystem::path ConvertedExecutableTarget(const char* function, const std::string& guest) {
    const auto own = HostExecutable::Own("posix_spawn");
    if (guest == MainExecutable) return own;
    std::error_code error;
    const auto name = std::filesystem::path(reinterpret_cast<const char8_t*>((HostExecutable::ConvertedName(guest, [function](const std::string& reason) { NotImplemented_nid_no_patch((std::string(function) + ": " + reason).c_str()); }) + own.extension().string()).c_str()));
    const auto target = own.parent_path() / name;
    if (!std::filesystem::is_regular_file(target, error))
        NotImplemented_nid_no_patch((std::string(function) + ": " + guest + " without its converted executable; relink with --executable " + std::string(guest.substr(ApplicationRoot.size()))).c_str());
    return target;
}

int HostOpenFlags(std::int32_t sceFlags) {
    if (File::InvalidOpenFlags(sceFlags)) throw std::invalid_argument("posix_spawn_file_actions_addopen: invalid flags");
    int f = 0;
    const int acc = sceFlags & SCE_KERNEL_O_ACCMODE;
    if (acc == SCE_KERNEL_O_RDONLY) f |= 0;
    else if (acc == SCE_KERNEL_O_WRONLY) f |= 1;
    else if (acc == SCE_KERNEL_O_RDWR) f |= 2;
    if (sceFlags & SCE_KERNEL_O_APPEND) f |= O_APPEND;
    if (sceFlags & SCE_KERNEL_O_CREAT) f |= O_CREAT;
    if (sceFlags & SCE_KERNEL_O_TRUNC) f |= O_TRUNC;
    if (sceFlags & SCE_KERNEL_O_EXCL) f |= O_EXCL;
    if (sceFlags & SCE_KERNEL_O_DIRECTORY) f |= O_DIRECTORY;
    return f;
}

std::string HexFlag(std::uint32_t value) {
    constexpr char digits[] = "0123456789abcdef";
    std::string text;
    if (value == 0) text.push_back('0');
    while (value > 0) {
        text.insert(text.begin(), digits[value & 0xfu]);
        value >>= 4;
    }
    return "0x" + text;
}

std::uint32_t SpawnAttributeFlags(PosixSpawnAttributes* const* attributes) {
    return attributes != nullptr && *attributes != nullptr ? static_cast<std::uint32_t>(static_cast<std::uint16_t>((*attributes)->flags)) : 0;
}

int HostSpawnError(int error) {
    return error == 0 ? 0 : GuestErrnoFromHost_nid_no_patch(error);
}

sigset_t GuestSetToHost(const GuestSignalSet& guestSet) {
    sigset_t hostSet;
    sigemptyset(&hostSet);
    constexpr int standardSignals[] = {
        0,
        SIGHUP,
        SIGINT,
        SIGQUIT,
        SIGILL,
        SIGTRAP,
        SIGABRT,
#ifdef SIGEMT
        SIGEMT,
#else
        0,
#endif
        SIGFPE,
        SIGKILL,
        SIGBUS,
        SIGSEGV,
        SIGSYS,
        SIGPIPE,
        SIGALRM,
        SIGTERM,
        SIGURG,
        SIGSTOP,
        SIGTSTP,
        SIGCONT,
        SIGCHLD,
        SIGTTIN,
        SIGTTOU,
        SIGIO,
        SIGXCPU,
        SIGXFSZ,
        SIGVTALRM,
        SIGPROF,
        SIGWINCH,
#ifdef SIGINFO
        SIGINFO,
#else
        0,
#endif
        SIGUSR1,
        SIGUSR2
    };
    for (int guest = 1; guest <= 31; ++guest) {
        const int host = standardSignals[guest];
        if (host != 0 && (guestSet.bits[0] & (1u << (guest - 1))) != 0)
            sigaddset(&hostSet, host);
    }
#if defined(SIGRTMIN) && defined(SIGRTMAX)
    for (int guest = 65; guest <= 126; ++guest) {
        if ((guestSet.bits[static_cast<std::size_t>(guest - 1) / 32] & (1u << ((guest - 1) % 32))) == 0) continue;
        const int host = SIGRTMIN + (guest - 65);
        if (host <= SIGRTMAX) sigaddset(&hostSet, host);
    }
#endif
    return hostSet;
}

int SpawnChild(const char* function, const std::string& guest, PosixSpawnFileActions* const* actions,
    PosixSpawnAttributes* const* attributes, std::int32_t* processId, char* const* arguments, char* const* environment) {
    const auto target = ConvertedExecutableTarget(function, guest);
    posix_spawnattr_t hostAttributes;
    posix_spawnattr_t* usedAttributes = nullptr;
    const std::uint32_t flags = SpawnAttributeFlags(attributes);
    if ((flags & ~SpawnFlagsImplemented) != 0)
        NotImplemented_nid_no_patch(("posix_spawn: the attribute flags " + HexFlag(flags)).c_str());
    if (flags != 0) {
        if (const int error = HostSpawnError(posix_spawnattr_init(&hostAttributes))) return error;
        usedAttributes = &hostAttributes;
        short hostFlags = 0;
        if ((flags & SpawnFlagResetIds) != 0) hostFlags |= POSIX_SPAWN_RESETIDS;
        if ((flags & SpawnFlagSetGroup) != 0) {
            hostFlags |= POSIX_SPAWN_SETPGROUP;
            posix_spawnattr_setpgroup(usedAttributes, (*attributes)->processGroup);
        }
        if ((flags & SpawnFlagSetSigDef) != 0) {
            hostFlags |= POSIX_SPAWN_SETSIGDEF;
            const sigset_t hostDefault = GuestSetToHost((*attributes)->signalDefault);
            posix_spawnattr_setsigdefault(usedAttributes, &hostDefault);
        }
        if ((flags & SpawnFlagSetSigMask) != 0) {
            hostFlags |= POSIX_SPAWN_SETSIGMASK;
            const sigset_t hostMask = GuestSetToHost((*attributes)->signalMask);
            posix_spawnattr_setsigmask(usedAttributes, &hostMask);
        }
        posix_spawnattr_setflags(usedAttributes, hostFlags);
    }
    posix_spawn_file_actions_t hostActions;
    posix_spawn_file_actions_t* usedActions = nullptr;
    if (actions != nullptr && !(*actions)->actions.empty()) {
        if (const int error = HostSpawnError(posix_spawn_file_actions_init(&hostActions))) {
            if (usedAttributes != nullptr) posix_spawnattr_destroy(usedAttributes);
            return error;
        }
        usedActions = &hostActions;
    }
    int result = 0;
    if (actions != nullptr && usedActions != nullptr)
        for (const auto& action : (*actions)->actions) {
            switch (action.kind) {
            case PosixSpawnFileActionKind::Close:
                result = HostSpawnError(posix_spawn_file_actions_addclose(usedActions, action.descriptor));
                break;
            case PosixSpawnFileActionKind::Duplicate:
                result = HostSpawnError(posix_spawn_file_actions_adddup2(usedActions, action.descriptor, action.newDescriptor));
                break;
            case PosixSpawnFileActionKind::Open: {
                int hostFlags = 0;
                try {
                    hostFlags = HostOpenFlags(action.openFlags);
                } catch (const std::invalid_argument&) {
                    result = InvalidArgument;
                    break;
                }
                std::filesystem::path native;
                if (const int error = ResolvePathError_nid_no_patch(action.path.c_str(), native)) result = error;
                else result = HostSpawnError(posix_spawn_file_actions_addopen(usedActions, action.descriptor, native.c_str(), hostFlags, action.mode));
                break;
            }
            }
            if (result != 0) break;
        }
    if (result == 0) {
        char* const* hostEnvironment = environment;
#if defined(__linux__)
        if (hostEnvironment == nullptr) hostEnvironment = environ;
#elif defined(__APPLE__)
        if (hostEnvironment == nullptr) hostEnvironment = *_NSGetEnviron();
#endif
        pid_t childPid = -1;
        result = HostSpawnError(posix_spawn(&childPid, target.c_str(), usedActions, usedAttributes, arguments, hostEnvironment));
        if (result == 0 && processId != nullptr) *processId = static_cast<std::int32_t>(childPid);
    }
    if (usedActions != nullptr) posix_spawn_file_actions_destroy(usedActions);
    if (usedAttributes != nullptr) posix_spawnattr_destroy(usedAttributes);
    return result;
}

}

extern "C" {

int APS5_VABI posix_spawnattr_init_nid_postfix(PosixSpawnAttributes** attributes) {
    if (attributes == nullptr) throw std::invalid_argument("posix_spawnattr_init: null attributes");
    auto* created = new (std::nothrow) PosixSpawnAttributes{};
    if (created == nullptr) return OutOfMemory;
    if (!GuestCopyOut_nid_no_patch(attributes, &created, sizeof(created))) {
        delete created;
        throw std::invalid_argument("posix_spawnattr_init: unwritable attributes");
    }
    return 0;
}

int APS5_VABI posix_spawnattr_destroy_nid_postfix(PosixSpawnAttributes** attributes) {
    if (attributes == nullptr) throw std::invalid_argument("posix_spawnattr_destroy: null attributes");
    delete LoadSpawnValue(attributes, "posix_spawnattr_destroy", "attributes");
    return 0;
}

int APS5_VABI posix_spawnattr_setflags_nid_postfix(PosixSpawnAttributes** attributes, std::int16_t flags) {
    Attributes(attributes, "posix_spawnattr_setflags").flags = flags;
    return 0;
}

int APS5_VABI posix_spawnattr_setsigdefault_nid_postfix(PosixSpawnAttributes** attributes, const GuestSignalSet* signalDefault) {
    auto& target = Attributes(attributes, "posix_spawnattr_setsigdefault");
    if (signalDefault == nullptr) throw std::invalid_argument("posix_spawnattr_setsigdefault: null signal set");
    target.signalDefault = LoadSpawnValue(signalDefault, "posix_spawnattr_setsigdefault", "signal set");
    return 0;
}

int APS5_VABI posix_spawnattr_getflags_nid_postfix(PosixSpawnAttributes* const* attributes, std::int16_t* flags) {
    const auto& source = Attributes(attributes, "posix_spawnattr_getflags");
    if (flags == nullptr) throw std::invalid_argument("posix_spawnattr_getflags: null flags");
    StoreSpawnValue(flags, source.flags, "posix_spawnattr_getflags", "flags");
    return 0;
}

int APS5_VABI posix_spawnattr_getpgroup_nid_postfix(PosixSpawnAttributes* const* attributes, std::int32_t* processGroup) {
    const auto& source = Attributes(attributes, "posix_spawnattr_getpgroup");
    if (processGroup == nullptr) throw std::invalid_argument("posix_spawnattr_getpgroup: null process group");
    StoreSpawnValue(processGroup, source.processGroup, "posix_spawnattr_getpgroup", "process group");
    return 0;
}

int APS5_VABI posix_spawnattr_getschedparam_nid_postfix(PosixSpawnAttributes* const* attributes, std::int32_t* schedulingParameter) {
    const auto& source = Attributes(attributes, "posix_spawnattr_getschedparam");
    if (schedulingParameter == nullptr) throw std::invalid_argument("posix_spawnattr_getschedparam: null scheduling parameter");
    StoreSpawnValue(schedulingParameter, source.schedulingPriority, "posix_spawnattr_getschedparam", "scheduling parameter");
    return 0;
}

int APS5_VABI posix_spawnattr_getschedpolicy_nid_postfix(PosixSpawnAttributes* const* attributes, std::int32_t* schedulingPolicy) {
    const auto& source = Attributes(attributes, "posix_spawnattr_getschedpolicy");
    if (schedulingPolicy == nullptr) throw std::invalid_argument("posix_spawnattr_getschedpolicy: null scheduling policy");
    StoreSpawnValue(schedulingPolicy, source.schedulingPolicy, "posix_spawnattr_getschedpolicy", "scheduling policy");
    return 0;
}

int APS5_VABI posix_spawnattr_getsigdefault_nid_postfix(PosixSpawnAttributes* const* attributes, GuestSignalSet* signalDefault) {
    const auto& source = Attributes(attributes, "posix_spawnattr_getsigdefault");
    if (signalDefault == nullptr) throw std::invalid_argument("posix_spawnattr_getsigdefault: null signal set");
    StoreSpawnValue(signalDefault, source.signalDefault, "posix_spawnattr_getsigdefault", "signal set");
    return 0;
}

int APS5_VABI posix_spawnattr_getsigmask_nid_postfix(PosixSpawnAttributes* const* attributes, GuestSignalSet* signalMask) {
    const auto& source = Attributes(attributes, "posix_spawnattr_getsigmask");
    if (signalMask == nullptr) throw std::invalid_argument("posix_spawnattr_getsigmask: null signal set");
    StoreSpawnValue(signalMask, source.signalMask, "posix_spawnattr_getsigmask", "signal set");
    return 0;
}

int APS5_VABI posix_spawnattr_setpgroup_nid_postfix(PosixSpawnAttributes** attributes, std::int32_t processGroup) {
    Attributes(attributes, "posix_spawnattr_setpgroup").processGroup = processGroup;
    return 0;
}

int APS5_VABI posix_spawnattr_setschedparam_nid_postfix(PosixSpawnAttributes** attributes, const std::int32_t* schedulingParameter) {
    auto& target = Attributes(attributes, "posix_spawnattr_setschedparam");
    if (schedulingParameter == nullptr) throw std::invalid_argument("posix_spawnattr_setschedparam: null scheduling parameter");
    target.schedulingPriority = LoadSpawnValue(schedulingParameter, "posix_spawnattr_setschedparam", "scheduling parameter");
    return 0;
}

int APS5_VABI posix_spawnattr_setschedpolicy_nid_postfix(PosixSpawnAttributes** attributes, std::int32_t schedulingPolicy) {
    Attributes(attributes, "posix_spawnattr_setschedpolicy").schedulingPolicy = schedulingPolicy;
    return 0;
}

int APS5_VABI posix_spawnattr_setsigmask_nid_postfix(PosixSpawnAttributes** attributes, const GuestSignalSet* signalMask) {
    auto& target = Attributes(attributes, "posix_spawnattr_setsigmask");
    if (signalMask == nullptr) throw std::invalid_argument("posix_spawnattr_setsigmask: null signal set");
    target.signalMask = LoadSpawnValue(signalMask, "posix_spawnattr_setsigmask", "signal set");
    return 0;
}

int APS5_VABI posix_spawn_file_actions_init_nid_postfix(PosixSpawnFileActions** actions) {
    if (actions == nullptr) throw std::invalid_argument("posix_spawn_file_actions_init: null file actions");
    auto* created = new (std::nothrow) PosixSpawnFileActions{};
    if (created == nullptr) return -1;
    if (!GuestCopyOut_nid_no_patch(actions, &created, sizeof(created))) {
        delete created;
        throw std::invalid_argument("posix_spawn_file_actions_init: unwritable file actions");
    }
    return 0;
}

int APS5_VABI posix_spawn_file_actions_destroy_nid_postfix(PosixSpawnFileActions** actions) {
    delete &FileActions(actions, "posix_spawn_file_actions_destroy");
    return 0;
}

int APS5_VABI posix_spawn_file_actions_addopen_nid_postfix(PosixSpawnFileActions** actions, int descriptor, const char* path, int openFlags, std::uint16_t mode) {
    if (descriptor < 0) return BadDescriptor;
    if (path == nullptr) throw std::invalid_argument("posix_spawn_file_actions_addopen: null path");
    auto& target = FileActions(actions, "posix_spawn_file_actions_addopen");
    try {
        return Append(target, {PosixSpawnFileActionKind::Open, descriptor, path, openFlags, mode, 0});
    } catch (const std::bad_alloc&) {
        return OutOfMemory;
    }
}

int APS5_VABI posix_spawn_file_actions_adddup2_nid_postfix(PosixSpawnFileActions** actions, int descriptor, int newDescriptor) {
    if (descriptor < 0 || newDescriptor < 0) return BadDescriptor;
    return Append(FileActions(actions, "posix_spawn_file_actions_adddup2"), {PosixSpawnFileActionKind::Duplicate, descriptor, {}, 0, 0, newDescriptor});
}

int APS5_VABI posix_spawn_file_actions_addclose_nid_postfix(PosixSpawnFileActions** actions, int descriptor) {
    if (descriptor < 0) return BadDescriptor;
    return Append(FileActions(actions, "posix_spawn_file_actions_addclose"), {PosixSpawnFileActionKind::Close, descriptor, {}, 0, 0, 0});
}

int SpawnProgram(const char* function, const char* file, bool searchesPath, PosixSpawnFileActions* const* actions,
    PosixSpawnAttributes* const* attributes, std::int32_t* processId, char* const* arguments, char* const* environment) {
    ErrorGuard guard;
    if (file == nullptr) throw std::invalid_argument(std::string(function) + ": null path");
    if (actions != nullptr) FileActions(actions, function);
    if (attributes != nullptr) Attributes(attributes, function);
    std::string found;
    if (!ProgramFound(file, searchesPath, found)) return NoSuchFile;
    if (arguments == nullptr) return Fault;
    std::int32_t ignoredProcessId = 0;
    return SpawnChild(function, found, actions, attributes, processId != nullptr ? processId : &ignoredProcessId, arguments, environment);
}

int APS5_VABI posix_spawn_nid_postfix(std::int32_t* processId, const char* path, PosixSpawnFileActions* const* actions, PosixSpawnAttributes* const* attributes, char* const* arguments, char* const* environment) {
    return SpawnProgram("posix_spawn", path, false, actions, attributes, processId, arguments, environment);
}

int APS5_VABI posix_spawnp_nid_postfix(std::int32_t* processId, const char* file, PosixSpawnFileActions* const* actions, PosixSpawnAttributes* const* attributes, char* const* arguments, char* const* environment) {
    return SpawnProgram("posix_spawnp", file, true, actions, attributes, processId, arguments, environment);
}

}
