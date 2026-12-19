#include "prx/libSceLibcInternal/include/Api.hpp"
#include "prx/libc/include/FilesystemError.hpp"
#include "prx/libc/include/General.hpp"
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#ifdef __APPLE__
#include "prx/libSceLibcInternal/include/Statvfs.hpp"
#include <cstring>
#include <sys/stat.h>
#include <sys/statvfs.h>
#endif

struct LibcStatvfs;

namespace {
int Fail(int error) {
    errno = error;
    return -1;
}

int HostError(int error) {
    switch (error) {
        case ENOENT: return 2;
        case EINTR: return 4;
        case EIO: return 5;
        case ENOMEM: return 12;
        case EACCES: return 13;
        case ENOTDIR: return 20;
        case EINVAL: return 22;
        case ENFILE: return 23;
        case EMFILE: return 24;
        case EAGAIN: return 35;
        case ELOOP: return 62;
        case ENAMETOOLONG: return 63;
        default: throw std::system_error(error, std::generic_category(), "statvfs: unsupported host error");
    }
}

#ifdef __APPLE__
int PathVolume(const std::filesystem::path& path, bool directory, LibcStatvfs* output) {
    struct statvfs host{};
    if (::statvfs(path.c_str(), &host) != 0) return Fail(HostError(errno));
    if (directory) {
        struct stat file{};
        if (::stat(path.c_str(), &file) != 0) return Fail(HostError(errno));
        if (!S_ISDIR(file.st_mode)) return Fail(20);
    }
    if (output == nullptr) return Fail(14);
    KernelStatfs volume{};
    if (host.f_flag & ST_RDONLY) volume.f_flags |= 0x1;
    if (host.f_flag & ST_NOSUID) volume.f_flags |= 0x8;
    volume.f_bsize = host.f_frsize != 0 ? host.f_frsize : host.f_bsize;
    volume.f_iosize = host.f_bsize;
    volume.f_blocks = host.f_blocks;
    volume.f_bfree = host.f_bfree;
    volume.f_bavail = static_cast<std::int64_t>(host.f_bavail);
    volume.f_files = host.f_files;
    volume.f_ffree = static_cast<std::int64_t>(host.f_favail);
    volume.f_namemax = static_cast<std::uint32_t>(host.f_namemax);
    const LibcStatvfs result = StatvfsFromStatfs(volume);
    if (!GuestCopyOut_nid_no_patch(output, &result, sizeof(result))) return Fail(14);
    return 0;
}
#else
struct Descriptor {
    int value;
    ~Descriptor() {
        const int saved = errno;
        ::close(value);
        errno = saved;
    }
};

int OpenMetadata(const std::filesystem::path& path, bool directory) {
    const int descriptor = ::open(path.c_str(), O_PATH | O_CLOEXEC | (directory ? O_DIRECTORY : 0));
    return descriptor < 0 ? Fail(HostError(errno)) : descriptor;
}
#endif
}

extern "C" int APS5_VABI statvfs_nid_postfix(const char* path, LibcStatvfs* output) {
    if (path == nullptr || output == nullptr) return Fail(14);
    std::string guestPath;
    if (const int error = CopyGuestPath_nid_no_patch(path, guestPath)) return Fail(error);
    if (guestPath.empty()) return Fail(2);
    const int saved = errno;
    const auto last = guestPath.back();
    const bool directory = last == '/' || last == '\\' || FinalPathComponentIsDot_nid_no_patch(guestPath.c_str());
    std::filesystem::path native;
    if (const int error = ResolvePathError_nid_no_patch(guestPath.c_str(), native)) return Fail(error);
#ifdef __APPLE__
    if (PathVolume(native, directory, output) != 0) return -1;
    errno = saved;
    return 0;
#else
    const int descriptor = OpenMetadata(native, directory);
    if (descriptor < 0) return -1;
    const Descriptor owner{descriptor};
    errno = saved;
    return fstatvfs_nid_postfix(descriptor, output);
#endif
}
