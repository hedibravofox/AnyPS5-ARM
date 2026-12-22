#include "prx/libkernel/include/Api.hpp"
#include "prx/libkernel/File/include/File.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>

static void Require(bool value) { if (!value) std::abort(); }

constexpr int GuestEperm = 1;
constexpr int GuestEbadf = 9;
constexpr int SceKernelErrorEperm = static_cast<int>(0x80020001);
constexpr int SceKernelErrorEbadf = static_cast<int>(0x80020009);

static bool Open(int fd) {
    const int duplicate = dup_nid_postfix(fd);
    if (duplicate < 0) return false;
    Require(close_nid_postfix(duplicate) == 0);
    return true;
}

static void RunClosedStdinChild(const char* executable) {
    const pid_t pid = ::fork();
    Require(pid >= 0);
    if (pid == 0) {
        ::close(0);
        char arg0[4096];
        std::strncpy(arg0, executable, sizeof(arg0) - 1);
        arg0[sizeof(arg0) - 1] = '\0';
        char flag[] = "--closed-stdin";
        char* argv[] = {arg0, flag, nullptr};
        ::execvp(arg0, argv);
        ::_exit(127);
    }
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        Require(errno == EINTR);
    }
    Require(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(int argc, char** argv) {
    const int entryErrno = errno;
    if (argc > 1 && std::strcmp(argv[1], "--closed-stdin") == 0) {
#if defined(__aarch64__)
        static_cast<void>(entryErrno);
#else
        Require(entryErrno == 0);
#endif
        Require(Open(0));
        Require(close_nid_postfix(0) == -1 && *__error_nid_postfix() == GuestEperm);
        Require(sceKernelClose(0) == SceKernelErrorEperm);
        return 0;
    }

    bool open[3];
    for (int fd = 0; fd < 3; ++fd) open[fd] = Open(fd);
    for (int fd = 0; fd < 3; ++fd) {
        if (!open[fd]) continue;
        Require(close_nid_postfix(fd) == -1 && *__error_nid_postfix() == GuestEperm);
        Require(sceKernelClose(fd) == SceKernelErrorEperm);
        Require(Open(fd));
    }
    *__error_nid_postfix() = 0;
    Require(dup_nid_postfix(-1) == -1 && *__error_nid_postfix() == GuestEbadf);

    int pipe[2];
    Require(pipe_nid_postfix(pipe) == 0);
    for (const int fd : pipe) Require(fd >= 3 || !open[fd]);
    const int dupRead = dup_nid_postfix(pipe[0]);
    Require(dupRead >= 0 && dupRead != pipe[0]);
    Require(close_nid_postfix(dupRead) == 0);
    Require(close_nid_postfix(pipe[0]) == 0 && close_nid_postfix(pipe[1]) == 0);
    Require(close_nid_postfix(pipe[0]) == -1 && *__error_nid_postfix() == GuestEbadf);
    *__error_nid_postfix() = 0;
    Require(dup_nid_postfix(pipe[0]) == -1 && *__error_nid_postfix() == GuestEbadf);
    Require(sceKernelClose(pipe[1]) == SceKernelErrorEbadf);
    Require(close_nid_postfix(-1) == -1 && *__error_nid_postfix() == GuestEbadf);
    Require(sceKernelClose(-1) == SceKernelErrorEbadf);
    Require(sceKernelClose(-2) == SceKernelErrorEbadf);

    RunClosedStdinChild(argv[0]);
    return 0;
}
