#include "prx/libc/include/LogFile.hpp"
#include "prx/libc/include/General.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace log_file {

namespace {

constexpr const char VariableName[] = "ANYPS5_LOG_FILE";


struct Identity {
    dev_t device = 0;
    ino_t node = 0;
    bool known = false;
};

Identity g_diverted[3];

std::string Describe(int code) {
    return std::string(std::strerror(code)) + " (errno " + std::to_string(code) + ")";
}


}


bool OpenAppend(const std::string& path, Handle& file, std::string& error) {
    const int descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
    if (descriptor < 0) {
        error = Describe(errno);
        return false;
    }
    file = descriptor;
    return true;
}

bool MakePipe(Pipe& pipe, std::string& error) {
    int descriptors[2];
    if (::pipe(descriptors) != 0) {
        error = Describe(errno);
        return false;
    }
    for (const int descriptor : descriptors) ::fcntl(descriptor, F_SETFD, FD_CLOEXEC);
    ::fcntl(descriptors[0], F_SETFL, ::fcntl(descriptors[0], F_GETFL) | O_NONBLOCK);
#ifdef F_SETPIPE_SZ
    ::fcntl(descriptors[1], F_SETPIPE_SZ, 1 << 20);
#endif
    pipe.read = descriptors[0];
    pipe.write = descriptors[1];
    return true;
}

Handle KeepStandard(int standard) {
    const int kept = ::fcntl(standard, F_DUPFD_CLOEXEC, 3);
    return kept < 0 ? NoHandle : kept;
}

bool Divert(int standard, Handle write) {
    struct stat information{};
    if (::fstat(static_cast<int>(write), &information) != 0) return false;
    if (::dup2(static_cast<int>(write), standard) != standard) return false;
    g_diverted[standard] = {information.st_dev, information.st_ino, true};
    return true;
}

void RestoreStandard(int standard, Handle original) {
    if (!g_diverted[standard].known) return;
    struct stat information{};
    if (::fstat(standard, &information) != 0 || information.st_dev != g_diverted[standard].device || information.st_ino != g_diverted[standard].node) return;
    g_diverted[standard].known = false;
    if (original == NoHandle) ::close(standard);
    else ::dup2(static_cast<int>(original), standard);
}

bool IsInteractive(Handle handle) {
    return ::isatty(static_cast<int>(handle)) == 1;
}

void PauseMicroseconds(long microseconds) {
    const timespec pause{0, microseconds * 1000};
    ::nanosleep(&pause, nullptr);
}

extern "C" bool LogFileWriteStreamWhole_nid_no_patch(std::FILE* stream, const char* text, std::size_t length) {
    flockfile(stream);
    const int descriptor = fileno(stream);
    bool written = std::fflush(stream) == 0 && descriptor >= 0;
    std::size_t done = 0;
    while (written && done < length) {
        const ssize_t result = ::write(descriptor, text + done, length - done);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) written = false;
        else done += static_cast<std::size_t>(result);
    }
    funlockfile(stream);
    return written;
}

void WriteStandardDirect(int standard, const char* text, std::size_t length) {
    const int kept = standard == StandardError ? HostStandardError_nid_no_patch() : -1;
    const int descriptor = kept >= 0 ? kept : standard;
    std::size_t done = 0;
    while (done < length) {
        const ssize_t result = ::write(descriptor, text + done, length - done);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) break;
        done += static_cast<std::size_t>(result);
    }
}

bool ReadVariable(std::string& value) {
    const char* text = std::getenv(VariableName);
    if (text == nullptr || *text == '\0') return false;
    value = text;
    return true;
}

void FailStartup(const std::string& message) {
    WriteStandardDirect(StandardError, message.data(), message.size());
    ::_exit(1);
}

bool WaitReadable(Handle read, int milliseconds) {
    pollfd request{static_cast<int>(read), POLLIN, 0};
    const int ready = ::poll(&request, 1, milliseconds);
    if (ready > 0 && (request.revents & POLLIN) != 0) return true;
    if (ready > 0) PauseMicroseconds(20000);
    return false;
}

long Pending(Handle read) {
    int available = 0;
    if (::ioctl(static_cast<int>(read), FIONREAD, &available) != 0) return -1;
    return available;
}

long ReadAvailable(Handle read, char* buffer, std::size_t capacity) {
    const ssize_t count = ::read(static_cast<int>(read), buffer, capacity);
    if (count >= 0) return static_cast<long>(count);
    return errno == EAGAIN || errno == EINTR ? 0 : -1;
}

bool WriteAll(Handle destination, const char* data, std::size_t length) {
    std::size_t done = 0;
    int stalled = 0;
    while (done < length) {
        const ssize_t result = ::write(static_cast<int>(destination), data + done, length - done);
        if (result < 0 && errno == EINTR) continue;
        if (result < 0 && errno == EAGAIN && stalled++ < 50) {
            pollfd request{static_cast<int>(destination), POLLOUT, 0};
            ::poll(&request, 1, 100);
            continue;
        }
        if (result <= 0) return false;
        done += static_cast<std::size_t>(result);
    }
    return true;
}

void Close(Handle handle) {
    if (handle != NoHandle) ::close(static_cast<int>(handle));
}


}
