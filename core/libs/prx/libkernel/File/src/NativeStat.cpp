#include "prx/libkernel/File/include/NativeStat.hpp"
#include "prx/libkernel/File/include/ArchivedFile.hpp"
#include "prx/libkernel/File/include/DirectoryDescriptor.hpp"
#include "prx/libc/include/General.hpp"

#include <algorithm>
#include <cerrno>
#include <stdexcept>
#include <string>

#if defined(__APPLE__)
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
using NativeStat = struct stat;
static int StatAt(const std::filesystem::path& p, NativeStat* st, int flags) {
    std::string rest = p.native();
    int directory = AT_FDCWD;
    while (rest.size() >= PATH_MAX) {
        const std::size_t split = rest.rfind('/', PATH_MAX - 1);
        if (split == std::string::npos) {
            if (directory != AT_FDCWD) ::close(directory);
            errno = ENAMETOOLONG;
            return -1;
        }
        const std::string prefix = split == 0 ? std::string("/") : rest.substr(0, split);
        const int next = ::openat(directory, prefix.c_str(), O_SEARCH | O_CLOEXEC);
        const int error = errno;
        if (directory != AT_FDCWD) ::close(directory);
        if (next < 0) {
            errno = error;
            return -1;
        }
        directory = next;
        rest.erase(0, split + 1);
        rest.erase(0, rest.find_first_not_of('/'));
    }
    const int result = ::fstatat(directory, rest.empty() ? "." : rest.c_str(), st, flags);
    const int error = errno;
    if (directory != AT_FDCWD) ::close(directory);
    errno = error;
    return result;
}
static int DoStat(const std::filesystem::path& p, NativeStat* st) {
    return StatAt(p, st, 0);
}
static int DoFstat(int fd, NativeStat* st) {
    return ::fstat(fd, st);
}
static int DoLstat(const std::filesystem::path& p, NativeStat* st) {
    return StatAt(p, st, AT_SYMLINK_NOFOLLOW);
}
#else
#include <sys/stat.h>
using NativeStat = struct stat;
static int DoStat(const std::filesystem::path& p, NativeStat* st) {
    return ::stat(p.c_str(), st);
}
static int DoFstat(int fd, NativeStat* st) {
    return ::fstat(fd, st);
}
static int DoLstat(const std::filesystem::path& p, NativeStat* st) {
    return ::lstat(p.c_str(), st);
}
#endif

static void CopyNativeStat(const NativeStat& st, FileStat* sb) {
    *sb = FileStat{};
    sb->st_mode = static_cast<std::uint16_t>(st.st_mode);
    sb->st_size = static_cast<std::int64_t>(st.st_size);
    sb->st_dev = static_cast<std::uint32_t>(st.st_dev);
    sb->st_ino = static_cast<std::uint32_t>(st.st_ino);
    sb->st_nlink = static_cast<std::uint16_t>(st.st_nlink);
    sb->st_rdev = static_cast<std::uint32_t>(st.st_rdev);
    sb->st_blksize = static_cast<std::uint32_t>(st.st_blksize);
    sb->st_blocks = static_cast<std::int64_t>(st.st_blocks);
#if defined(__APPLE__)
    sb->st_atim.tv_sec = static_cast<std::int64_t>(st.st_atimespec.tv_sec);
    sb->st_atim.tv_nsec = static_cast<std::int64_t>(st.st_atimespec.tv_nsec);
    sb->st_mtim.tv_sec = static_cast<std::int64_t>(st.st_mtimespec.tv_sec);
    sb->st_mtim.tv_nsec = static_cast<std::int64_t>(st.st_mtimespec.tv_nsec);
    sb->st_ctim.tv_sec = static_cast<std::int64_t>(st.st_ctimespec.tv_sec);
    sb->st_ctim.tv_nsec = static_cast<std::int64_t>(st.st_ctimespec.tv_nsec);
#else
    sb->st_atim.tv_sec = static_cast<std::int64_t>(st.st_atim.tv_sec);
    sb->st_atim.tv_nsec = static_cast<std::int64_t>(st.st_atim.tv_nsec);
    sb->st_mtim.tv_sec = static_cast<std::int64_t>(st.st_mtim.tv_sec);
    sb->st_mtim.tv_nsec = static_cast<std::int64_t>(st.st_mtim.tv_nsec);
    sb->st_ctim.tv_sec = static_cast<std::int64_t>(st.st_ctim.tv_sec);
    sb->st_ctim.tv_nsec = static_cast<std::int64_t>(st.st_ctim.tv_nsec);
#endif
#if defined(__APPLE__)
    sb->st_birthtim.tv_sec = static_cast<std::int64_t>(st.st_birthtimespec.tv_sec);
    sb->st_birthtim.tv_nsec = static_cast<std::int64_t>(st.st_birthtimespec.tv_nsec);
#elif defined(__linux__) || defined(__EMSCRIPTEN__)
    sb->st_birthtim = sb->st_ctim;
#else
    sb->st_birthtim.tv_sec = static_cast<std::int64_t>(st.st_birthtim.tv_sec);
    sb->st_birthtim.tv_nsec = static_cast<std::int64_t>(st.st_birthtim.tv_nsec);
#endif
    if ((sb->st_mode & 0170000) == 0040000) sb->st_blksize = 0x10000;
}

namespace File {

void FillFileStat(const std::filesystem::path& nativePath, FileStat* sb) {
    if (!TryFillFileStat(nativePath, sb)) {
        throw std::runtime_error(std::string("FillFileStat: stat failed for ") + nativePath.string());
    }
}

bool TryFillFileStat(const std::filesystem::path& nativePath, FileStat* sb) {
    NativeStat st{};
    if (DoStat(nativePath, &st) != 0) return false;
    CopyNativeStat(st, sb);
    return true;
}

void FillFileStat(int nativeDescriptor, FileStat* sb) {
    NativeStat st{};
    if (DoFstat(nativeDescriptor, &st) != 0) {
        throw std::runtime_error(std::string("FillFileStat: fstat failed for fd ") + std::to_string(nativeDescriptor));
    }
    CopyNativeStat(st, sb);
}

bool FillFileStatFromDescriptor(int fd, FileStat* sb) {
    if (FillArchivedStatFromDescriptor(fd, sb)) return true;
    if (File::IsDirectoryDescriptor(fd) && !File::IsNativeDirectoryDescriptor(fd)) {
        const auto directory = DirectoryDescriptorPath(fd);
        if (!directory) { errno = ENOENT; return false; }
        if (FillArchivedStat(*directory, sb)) return true;
        if (TryFillFileStat(*directory, sb)) return true;
        errno = ENOENT;
        return false;
    }
    NativeStat st{};
    if (DoFstat(fd, &st) != 0) return false;
    CopyNativeStat(st, sb);
    return true;
}

bool FillLinkStat(const std::filesystem::path& nativePath, FileStat* sb) {
    NativeStat st{};
    if (DoLstat(nativePath, &st) != 0) return false;
    CopyNativeStat(st, sb);
    return true;
}

}
