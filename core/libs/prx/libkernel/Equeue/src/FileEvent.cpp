#include "prx/libkernel/include/Api.hpp"
#include "prx/libkernel/Equeue/Equeue.hpp"
#include "prx/libc/include/HostThread.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libkernel/File/include/File.hpp"
#include "prx/libkernel/Socket/include/SocketRuntime.hpp"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/event.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr int GUEST_EBADF = 9;
constexpr int GUEST_EINVAL = 22;
static_assert(NOTE_DELETE == 0x0001 && NOTE_WRITE == 0x0002 && NOTE_EXTEND == 0x0004 && NOTE_ATTRIB == 0x0008 &&
    NOTE_LINK == 0x0010 && NOTE_RENAME == 0x0020);
constexpr std::uint32_t MAPPED_NOTES = NOTE_DELETE | NOTE_WRITE | NOTE_EXTEND | NOTE_ATTRIB | NOTE_LINK | NOTE_RENAME;

class VnodeWatch {
public:
    VnodeWatch(const KernelEqueueRef& owner, std::uintptr_t descriptor, std::uint32_t notes) : queue(owner), ident(descriptor), interest(notes) {
        int ends[2];
        if (::pipe(ends) != 0) {
            throw std::runtime_error("EVFILT_VNODE: pipe failed, errno=" + std::to_string(errno));
        }
        stopEvent = ends[0];
        stopSignal = ends[1];
        ::fcntl(stopEvent, F_SETFD, FD_CLOEXEC);
        ::fcntl(stopSignal, F_SETFD, FD_CLOEXEC);
    }

    ~VnodeWatch() {
        ::close(stopEvent);
        ::close(stopSignal);
    }

    VnodeWatch(const VnodeWatch&) = delete;
    VnodeWatch& operator=(const VnodeWatch&) = delete;

    void Stop() {
        stopped.store(true);
        const char one = 1;
        const auto written = ::write(stopSignal, &one, sizeof(one));
        static_cast<void>(written);
    }

    void Deliver(std::uint32_t hint);

    std::uint32_t Interest() const { return interest.load(); }
    void SetInterest(std::uint32_t notes) { interest.store(notes); }

    int StopEvent() const { return stopEvent; }

private:
    std::weak_ptr<KernelEqueuePrivate> queue;
    std::uintptr_t ident;
    std::atomic<std::uint32_t> interest;
    std::atomic<bool> stopped{false};
    int stopEvent = -1;
    int stopSignal = -1;
};

struct VnodeHint {
    const VnodeWatch* watch;
    std::uint32_t hint;
};

void VnodeWatch::Deliver(std::uint32_t hint) {
    if (hint == 0 || stopped.load()) {
        return;
    }
    const auto owner = queue.lock();
    if (!owner) {
        return;
    }
    VnodeHint message{this, hint};
    owner->TriggerEvent(ident, EVFILT_VNODE, &message);
}

struct HostWatch {
    int notify = -1;
    int target = -1;
};

void CloseHostWatch(HostWatch& host) {
    for (int* descriptor : {&host.notify, &host.target}) {
        if (*descriptor >= 0) {
            ::close(*descriptor);
            *descriptor = -1;
        }
    }
}

void RunHostWatch(std::shared_ptr<VnodeWatch> watch, HostWatch host) {
    struct kevent stop {};
    EV_SET(&stop, watch->StopEvent(), EVFILT_READ, EV_ADD, 0, 0, nullptr);
    if (::kevent(host.notify, &stop, 1, nullptr, 0, nullptr) < 0) {
        const int error = errno;
        CloseHostWatch(host);
        throw std::runtime_error("EVFILT_VNODE: registering the stop event failed, errno=" + std::to_string(error));
    }
    for (;;) {
        struct kevent event {};
        if (::kevent(host.notify, nullptr, 0, &event, 1, nullptr) < 0) {
            if (errno == EINTR) {
                continue;
            }
            const int error = errno;
            CloseHostWatch(host);
            throw std::runtime_error("EVFILT_VNODE: kevent failed, errno=" + std::to_string(error));
        }
        if (event.filter != EVFILT_VNODE) {
            break;
        }
        auto notes = event.fflags & MAPPED_NOTES;
        if ((notes & NOTE_DELETE) != 0) {
            notes &= ~NOTE_LINK;
        }
        watch->Deliver(notes);
    }
    CloseHostWatch(host);
}

int OpenHostWatch(int descriptor, std::uint32_t, HostWatch& host) {
    struct stat status {};
    if (::fstat(descriptor, &status) != 0) {
        return GUEST_EBADF;
    }
    if (S_ISFIFO(status.st_mode) || S_ISSOCK(status.st_mode)) {
        return GUEST_EINVAL;
    }
    if (!S_ISREG(status.st_mode) && !S_ISDIR(status.st_mode)) {
        NotImplemented_nid_no_patch("EVFILT_VNODE: a descriptor that is not a file or a directory");
    }
    host.target = ::fcntl(descriptor, F_DUPFD_CLOEXEC, 0);
    if (host.target < 0) {
        const int error = errno;
        CloseHostWatch(host);
        throw std::runtime_error("EVFILT_VNODE: duplicating the watched descriptor failed, errno=" + std::to_string(error));
    }
    host.notify = ::kqueue();
    struct kevent change {};
    EV_SET(&change, host.target, EVFILT_VNODE, EV_ADD | EV_CLEAR, MAPPED_NOTES, 0, nullptr);
    if (host.notify < 0 || ::kevent(host.notify, &change, 1, nullptr, 0, nullptr) < 0) {
        const int error = errno;
        CloseHostWatch(host);
        throw std::runtime_error("EVFILT_VNODE: kqueue failed, errno=" + std::to_string(error));
    }
    return 0;
}

void TriggerVnode(KernelEqueueEvent* event, void* data) {
    const auto* message = static_cast<const VnodeHint*>(data);
    if (event->filter.data != message->watch) {
        return;
    }
    if ((message->watch->Interest() & message->hint) != 0) {
        event->event.fflags |= message->hint;
    }
    event->triggered = event->event.fflags != 0;
}

void StopVnode(KernelEqueue, KernelEqueueEvent* event) {
    static_cast<VnodeWatch*>(event->filter.data)->Stop();
}

int VnodeDescriptorError(int descriptor) {
    if (descriptor < 0) {
        return GUEST_EBADF;
    }
    if (GuestSockets::IsOpen(descriptor)) {
        return GUEST_EINVAL;
    }
    if (!DescriptorIsOpen_nid_no_patch(descriptor)) {
        return GUEST_EBADF;
    }
    return IsKqueueDescriptor_nid_no_patch(descriptor) ? GUEST_EINVAL : 0;
}

}

void RequireVnodeNotes(std::uint32_t fflags) {
    if ((fflags & ~MAPPED_NOTES) != 0) {
        NotImplemented_nid_no_patch(("EVFILT_VNODE: fflags " + std::to_string(fflags & ~MAPPED_NOTES)).c_str());
    }
}

void SetVnodeNotes(KernelEqueueEvent& event, std::uint32_t fflags) {
    static_cast<VnodeWatch*>(event.filter.data)->SetInterest(fflags);
}

int AddVnodeEvent(const KernelEqueueRef& queue, int descriptor, std::uint32_t fflags, std::uint16_t flags, void* udata) {
    RequireVnodeNotes(fflags);
    if (const int error = VnodeDescriptorError(descriptor)) {
        return error;
    }
    HostWatch host;
    if (const int error = OpenHostWatch(descriptor, fflags, host)) {
        return error;
    }
    std::shared_ptr<VnodeWatch> watch;
    try {
        watch = std::make_shared<VnodeWatch>(queue, static_cast<std::uintptr_t>(descriptor), fflags);
    } catch (...) {
        CloseHostWatch(host);
        throw;
    }
    KernelEqueueEvent event{};
    event.event.ident = static_cast<std::uintptr_t>(descriptor);
    event.event.filter = EVFILT_VNODE;
    event.event.flags = flags;
    event.event.udata = udata;
    event.filter.data = watch.get();
    event.filter.owner = watch;
    event.filter.triggerFunc = TriggerVnode;
    event.filter.deleteEventFunc = StopVnode;
    const int result = queue->AddEvent(event);
    bool registered = false;
    if (result == EQUEUE_OK) {
        queue->EditEvent(event.event.ident, EVFILT_VNODE, [&registered, &watch](KernelEqueueEvent& added) {
            registered = added.filter.data == watch.get();
        });
    }
    if (!registered) {
        CloseHostWatch(host);
        return result == EQUEUE_OK ? 0 : result & 0xffff;
    }
    Libc::StartHostThread([watch, host = std::move(host)]() mutable {
        try {
            RunHostWatch(watch, std::move(host));
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            std::fflush(stderr);
        }
    }).detach();
    return 0;
}

extern "C" {

int APS5_VABI sceKernelAddFileEvent(KernelEqueue eq, int fd, int watch, void* udata) {
    const auto queue = EqueuePin_nid_postfix(eq);
    if (!queue) {
        return SCE_KERNEL_ERROR_EBADF;
    }
    const auto notes = static_cast<std::uint32_t>(watch);
    RequireVnodeNotes(notes);
    if (const int error = VnodeDescriptorError(fd)) {
        return SceKernelError(error);
    }
    const int edited = queue->EditEvent(static_cast<std::uintptr_t>(fd), EVFILT_VNODE, [notes, udata](KernelEqueueEvent& event) {
        event.event.udata = udata;
        SetVnodeNotes(event, notes);
    });
    if (edited != SCE_KERNEL_ERROR_ENOENT) {
        return edited;
    }
    const int error = AddVnodeEvent(queue, fd, notes, EV_CLEAR, udata);
    return error == 0 ? EQUEUE_OK : SceKernelError(error);
}

int APS5_VABI sceKernelDeleteFileEvent(KernelEqueue eq, int fd) {
    if (!EqueuePin_nid_postfix(eq)) {
        return SCE_KERNEL_ERROR_EBADF;
    }
    if (fd < 0 || (!GuestSockets::IsOpen(fd) && !DescriptorIsOpen_nid_no_patch(fd))) {
        return SCE_KERNEL_ERROR_EBADF;
    }
    return EqueueDeleteEvent_nid_postfix(eq, static_cast<std::uintptr_t>(fd), EVFILT_VNODE);
}

}
