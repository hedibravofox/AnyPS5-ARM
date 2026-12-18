#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/FilesystemError.hpp"
#include "prx/libc/include/RenameDot.hpp"
#include "prx/libc/include/General.hpp"
#include <cerrno>
#include <filesystem>
#include <new>
#ifdef __APPLE__
#include <string>
#include <sys/stat.h>
#endif

static bool IsWindowsLink(const std::filesystem::path&) {
    return false;
}

std::error_code RenameNative_nid_no_patch(const std::filesystem::path& source, const std::filesystem::path& destination, [[maybe_unused]] bool replacesExisting) {
    namespace fs = std::filesystem;
    std::error_code error;
    fs::rename(source, destination, error);
#ifdef __APPLE__
    if (error == std::errc::permission_denied && replacesExisting) {
        struct stat from{};
        struct stat to{};
        if (::lstat(source.c_str(), &from) == 0 && ::lstat(destination.c_str(), &to) == 0 && S_ISDIR(from.st_mode) && S_ISDIR(to.st_mode) && (to.st_mode & S_IWUSR) == 0) {
            const auto target = "/.vol/" + std::to_string(to.st_dev) + "/" + std::to_string(to.st_ino);
            const mode_t mode = to.st_mode & 07777;
            if (::chmod(target.c_str(), mode | S_IWUSR) == 0) {
                error.clear();
                fs::rename(source, destination, error);
                struct stat left{};
                if (::stat(target.c_str(), &left) == 0 && left.st_ino == to.st_ino) ::chmod(target.c_str(), mode);
            }
        }
    }
#endif
    if (error == std::errc::file_exists) return std::make_error_code(std::errc::directory_not_empty);
    return error;
}


static std::filesystem::file_status LinkStatus(const std::filesystem::path& path, std::error_code& error) {
    const auto status = std::filesystem::symlink_status(path, error);
    return status;
}

static int RenamePath_nid_no_patch(const std::filesystem::path& source, const std::filesystem::path& destination) {
    constexpr int GuestEnoent = 2;
    constexpr int GuestEnotdir = 20;
    constexpr int GuestEisdir = 21;
    constexpr int GuestEinval = 22;
    constexpr int GuestEnotempty = 66;
    namespace fs = std::filesystem;
    std::error_code error;
    const auto& actualSource = source;
    const auto& actualDest = destination;
    const auto sourceStatus = LinkStatus(actualSource, error);
    if (error && error != std::errc::no_such_file_or_directory) return FilesystemError(error);
    if (sourceStatus.type() == fs::file_type::not_found) return GuestEnoent;

    const bool sourceIsDirectory = fs::is_directory(sourceStatus) && !IsWindowsLink(actualSource);
    fs::path strippedDest = actualDest;
    if (sourceIsDirectory) {
        while (!strippedDest.has_filename() && strippedDest != strippedDest.parent_path()) strippedDest = strippedDest.parent_path();
    }
    const auto& checkedDest = strippedDest;

    const auto parent = checkedDest.parent_path().empty() ? fs::path(".") : checkedDest.parent_path();
    error.clear();
    const auto parentStatus = fs::status(parent, error);
    if (error) return FilesystemError(error);
    if (!fs::exists(parentStatus)) return GuestEnoent;
    if (!fs::is_directory(parentStatus)) return GuestEnotdir;

    error.clear();
    const auto destinationStatus = LinkStatus(checkedDest, error);
    if (error && error != std::errc::no_such_file_or_directory) return FilesystemError(error);
    const bool destinationExists = destinationStatus.type() != fs::file_type::not_found;
    const bool destinationIsDirectory = destinationExists && fs::is_directory(destinationStatus) && !IsWindowsLink(checkedDest);
    bool sameFile = false;
    if (destinationExists) {
        error.clear();
        sameFile = fs::equivalent(actualSource, checkedDest, error);
        if (error == std::errc::no_such_file_or_directory) error.clear();
#ifdef __APPLE__
        if (error == std::errc::not_supported) error.clear();
#endif
        if (error) return FilesystemError(error);
        if (!sameFile && sourceIsDirectory && !destinationIsDirectory) return GuestEnotdir;
        if (!sameFile && !sourceIsDirectory && destinationIsDirectory) return GuestEisdir;
    }
    if (sourceIsDirectory && !sameFile) {
        error.clear();
        const auto canonicalSource = fs::weakly_canonical(actualSource, error);
        if (error) return FilesystemError(error);
        const auto canonicalDestination = fs::weakly_canonical(checkedDest, error);
        if (error) return FilesystemError(error);
        const auto relative = canonicalDestination.lexically_relative(canonicalSource);
        if (!relative.empty() && *relative.begin() != "..") return GuestEinval;
    }
    error = RenameNative_nid_no_patch(actualSource, checkedDest, destinationExists && (!sourceIsDirectory || !sameFile));
    return error ? FilesystemError(error) : 0;
}

static int SourceLookupError_nid_no_patch(const std::filesystem::path& source) {
    std::error_code status;
    const auto& actualSource = source;
    const auto sourceStatus = LinkStatus(actualSource, status);
    if (HasNonDirectoryPrefix_nid_no_patch(source)) return 20;
    if (status && status != std::errc::no_such_file_or_directory) return FilesystemError(status);
    return sourceStatus.type() == std::filesystem::file_type::not_found ? 2 : 0;
}

extern "C" int RenameGuestPath_nid_no_patch(const char* from, const char* to) {
    std::string fromCopy;
    if (const int error = CopyGuestPath_nid_no_patch(from, fromCopy)) { errno = error; return -1; }
    from = fromCopy.c_str();
    if (fromCopy.empty()) { errno = 2; return -1; }
    if (const int dot = RenameDotError_nid_no_patch(from)) { errno = dot; return -1; }
    std::string toCopy;
    int destinationError = CopyGuestPath_nid_no_patch(to, toCopy);
    if (destinationError == 0) {
        to = toCopy.c_str();
        destinationError = toCopy.empty() ? 2 : RenameDotError_nid_no_patch(to);
    }
    try {
        const auto source = ResolvePath_nid_no_patch(from);
        if (destinationError) {
            const int sourceError = SourceLookupError_nid_no_patch(source);
            errno = sourceError ? sourceError : destinationError;
            return -1;
        }
        const auto destination = ResolvePath_nid_no_patch(to);
        int error = RenamePath_nid_no_patch(source, destination);
        if (error == 2) {
            std::error_code status;
            const auto& actualSource = source;
            if (HasNonDirectoryPrefix_nid_no_patch(source) || (std::filesystem::exists(actualSource, status) && HasNonDirectoryPrefix_nid_no_patch(destination))) error = 20;
        }
        if (error) { errno = error; return -1; }
        RecordWrittenPath_nid_no_patch(source);
        RecordWrittenPath_nid_no_patch(destination);
        return 0;
    } catch (const std::bad_alloc&) { errno = 12; return -1; }
      catch (const std::filesystem::filesystem_error& error) {
        errno = FilesystemError(error.code());
        return -1;
    }
}

extern "C" int APS5_VABI rename_nid_postfix(const char* from, const char* to) {
    return RenameGuestPath_nid_no_patch(from, to);
}
