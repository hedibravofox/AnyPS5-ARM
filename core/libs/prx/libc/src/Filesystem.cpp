#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/FilesystemError.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/AppArchive.hpp"
#include <cerrno>
#include <stdexcept>
#include <vector>
#include <unistd.h>


extern "C" int APS5_VABI access_nid_postfix(const char* path, int mode) {
    if (mode < 0 || (mode & ~7)) { errno = 22; return -1; }
    if (!path) { errno = 14; return -1; }
    std::string copy;
    if (const int error = CopyGuestPath_nid_no_patch(path, copy)) { errno = error; return -1; }
    if (copy.empty()) { errno = 2; return -1; }
    try {
        const auto resolved = ResolveArchivedPath_nid_no_patch(copy.c_str());
        if (AppArchiveOnly_nid_no_patch(resolved)) {
            AppArchiveNode node{};
            if (!AppArchiveLookup_nid_no_patch(resolved, &node)) throw std::logic_error("access: " + resolved.string() + " left app0.zar while checking it");
            if (mode == 0 || mode == 4 || (node.Directory && (mode & 2) == 0)) return 0;
            if ((mode & 2) == 0) { errno = 13; return -1; }
            NotImplemented_nid_no_patch(("access for writing to the app0.zar entry " + copy).c_str());
        }
        if (::access(resolved.c_str(), mode) == 0) return 0;
        errno = FilesystemError(std::error_code(errno, std::generic_category()));
        return -1;
    } catch (const std::bad_alloc&) { errno = 12; return -1; }
      catch (const std::filesystem::filesystem_error& error) {
        errno = FilesystemError(error.code()); return -1;
    }
}

extern "C" bool ExecutePermission_nid_no_patch(const std::filesystem::path& native) {
    return ::access(native.c_str(), X_OK) == 0;
}

extern "C" int APS5_VABI remove_nid_postfix(const char* path) {
    if (!path) { errno = 14; return -1; }
    std::string copy;
    if (const int error = CopyGuestPath_nid_no_patch(path, copy)) { errno = error; return -1; }
    if (copy.empty()) { errno = 2; return -1; }
    try {
        const auto resolved = ResolvePath_nid_no_patch(copy.c_str());
        if (FinalPathComponentIsDot_nid_no_patch(copy.c_str())) {
            std::error_code statusError;
            const auto status = std::filesystem::status(resolved, statusError);
            if (statusError) { errno = FilesystemError(statusError); return -1; }
            if (!std::filesystem::exists(status)) { errno = 2; return -1; }
            if (!std::filesystem::is_directory(status)) { errno = 20; return -1; }
            errno = 22;
            return -1;
        }
        std::error_code error;
        const bool removed = std::filesystem::remove(resolved, error);
        if (error || !removed) {
            errno = error ? FilesystemError(error) : 2;
            if (errno == 2) errno = NotFoundError_nid_no_patch(resolved);
            return -1;
        }
        RecordWrittenPath_nid_no_patch(resolved);
        return 0;
    } catch (const std::bad_alloc&) { errno = 12; return -1; }
      catch (const std::filesystem::filesystem_error& error) {
        errno = FilesystemError(error.code());
        return -1;
    }
}
