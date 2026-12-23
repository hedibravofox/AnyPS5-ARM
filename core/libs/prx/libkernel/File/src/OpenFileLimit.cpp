#include <cerrno>
#include <cstddef>
#include <system_error>
#include <sys/resource.h>
#include <sys/sysctl.h>

namespace {

struct OpenFileLimit {
    OpenFileLimit() {
        rlimit limit{};
        if (getrlimit(RLIMIT_NOFILE, &limit) != 0) throw std::system_error(errno, std::generic_category(), "read open file limit");
        rlim_t usable = limit.rlim_max;
        int perProcess = 0;
        std::size_t size = sizeof(perProcess);
        if (sysctlbyname("kern.maxfilesperproc", &perProcess, &size, nullptr, 0) != 0) throw std::system_error(errno, std::generic_category(), "read kern.maxfilesperproc");
        if (perProcess > 0 && (usable == RLIM_INFINITY || static_cast<rlim_t>(perProcess) < usable)) usable = static_cast<rlim_t>(perProcess);
        if (usable == RLIM_INFINITY) return;
        if (limit.rlim_cur == usable && limit.rlim_max == usable) return;
        limit.rlim_cur = usable;
        limit.rlim_max = usable;
        if (setrlimit(RLIMIT_NOFILE, &limit) != 0) throw std::system_error(errno, std::generic_category(), "raise open file limit");
    }
} openFileLimit;

}

