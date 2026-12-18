#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_FILESTREAM_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_FILESTREAM_HPP

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <cstdint>
#include <cstddef>
#include <type_traits>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__GLIBC__)
#include <stdio_ext.h>
extern "C" int _IO_switch_to_get_mode(std::FILE* stream);
#endif
extern "C" int DuplicateHostDescriptor_nid_no_patch(int descriptor);
extern "C" void LibcRegisterClosedDescriptors_nid_no_patch(void* (*begin)(int descriptor), void (*end)(void* closing));
extern "C" void* BeginClosingDescriptor_nid_no_patch(int descriptor);
extern "C" void EndClosingDescriptor_nid_no_patch(void* closing);

class ClosingDescriptor {
public:
    ClosingDescriptor([[maybe_unused]] std::FILE* stream, int descriptor)
        : _closing(BeginClosingDescriptor_nid_no_patch(descriptor)) {}
    ~ClosingDescriptor() { EndClosingDescriptor_nid_no_patch(_closing); }
    ClosingDescriptor(const ClosingDescriptor&) = delete;
    ClosingDescriptor& operator=(const ClosingDescriptor&) = delete;

private:
    void* _closing;
};

struct GuestFilePrefix {
    unsigned char* position = nullptr;
    std::int32_t readRemaining = 0;
    std::int32_t writeRemaining = 0;
    std::int16_t flags = 0;
    std::int16_t descriptor = -1;
    unsigned char* buffer = nullptr;
    std::int32_t bufferSize = 0;
    std::int32_t bufferPadding = 0;
    std::int32_t lineBufferSize = 0;
};
static_assert(offsetof(GuestFilePrefix, flags) == 16);
static_assert(offsetof(GuestFilePrefix, descriptor) == 18);
static_assert(offsetof(GuestFilePrefix, buffer) == 24);
static_assert(offsetof(GuestFilePrefix, lineBufferSize) == 40);

// FileStream is not standard-layout; mirror only its fixed host-handle prefix so
// the probe offset is computed from a standard-layout type without starting a FileStream lifetime.
struct FileStreamHostProbeLayout {
    GuestFilePrefix guest;
    std::byte reserved[256 - sizeof(GuestFilePrefix)];
    std::FILE* handle;
};
static_assert(std::is_standard_layout_v<FileStreamHostProbeLayout>);
static_assert(offsetof(FileStreamHostProbeLayout, handle) == 256);

static constexpr const char* FOPEN_EXT_VERT = ".vert";
static constexpr const char* FOPEN_MSG_NULL_ARG = "null argument";
static constexpr const char* FOPEN_MSG_NOT_FOUND = "file not found";
static constexpr const char* FOPEN_MSG_OPEN_FAILED = "open failed";

extern "C" int KeepHostStandardError_nid_no_patch();
extern "C" int KeepHostStandardOutput_nid_no_patch();

class FileStream;
extern "C" std::recursive_mutex& FileStreamRegistryMutex_nid_no_patch();
extern "C" FileStream*& FileStreamRegistryHead_nid_no_patch();
void RegisterFileStream_nid_no_patch(FileStream* stream, std::shared_ptr<std::recursive_mutex> preallocatedGate = {});
void UnlinkFileStream_nid_no_patch(FileStream* stream);
std::shared_ptr<std::recursive_mutex> PinFileStreamIfValid_nid_no_patch(FileStream* stream, bool allowRetiredStatic = false);
void UnpinFileStream_nid_no_patch(FileStream* stream);
void RetireFileStream_nid_no_patch(FileStream* stream);
std::optional<std::uint64_t> ReserveFileStreamReopen_nid_no_patch(FileStream* stream);
void PublishFileStreamReopen_nid_no_patch(FileStream* stream, std::uint64_t reservation);
void CancelFileStreamReopenReservation_nid_no_patch(std::uint64_t reservation);
bool IsFileStreamInSnapshot_nid_no_patch(FileStream* stream, std::uint64_t snapshot);
std::uint64_t FileStreamRegistrySnapshot_nid_no_patch();
std::pair<FileStream*, std::shared_ptr<std::recursive_mutex>>
    PinNextFileStream_nid_no_patch(std::uint64_t& cursor);
void DetachFileStreamAliasesForNative_nid_no_patch(FileStream* source, std::FILE* native);
void SynchronizeFileStreamAliases_nid_no_patch(FileStream* source, std::FILE* members,
    std::uint64_t snapshot = std::numeric_limits<std::uint64_t>::max());
extern "C" void NoteExplicitNativeLock_nid_no_patch(std::FILE* native);
extern "C" bool ForgetExplicitNativeLock_nid_no_patch(std::FILE* native);
extern "C" void ReleaseExplicitNativeLocks_nid_no_patch(std::FILE* native);
extern "C" std::uint32_t SuspendExplicitNativeLocks_nid_no_patch(std::FILE* native);
extern "C" void ResumeExplicitNativeLocks_nid_no_patch(std::FILE* native, std::uint32_t held);
extern "C" void DropIdleExplicitNativeLocks_nid_no_patch(std::FILE* native);
extern "C" int CloseNativeReleasingExplicitLocks_nid_no_patch(std::FILE* native);

class FileStream {
    GuestFilePrefix _guest{};
    std::byte _reserved[256 - sizeof(GuestFilePrefix)]{};
    std::FILE* _handle;
    bool _dynamic;
    bool guestError = false;
    bool randomDevice = false;
    bool directory = false;
    std::atomic<int> _orientation{0};
    char16_t lowSurrogate = 0;
    unsigned pushedBack = 0;
    FileStream* _nextStream_nid_no_patch = nullptr;
    std::shared_ptr<std::recursive_mutex> _gate_nid_no_patch;
    std::uint64_t _registryId_nid_no_patch = 0;
    std::uint32_t _pinCount_nid_no_patch = 0;
    bool _registered_nid_no_patch = false;
    bool _retired_nid_no_patch = false;

    friend void RegisterFileStream_nid_no_patch(FileStream*, std::shared_ptr<std::recursive_mutex>);
    friend void UnlinkFileStream_nid_no_patch(FileStream*);
    friend std::shared_ptr<std::recursive_mutex> PinFileStreamIfValid_nid_no_patch(FileStream*, bool);
    friend void UnpinFileStream_nid_no_patch(FileStream*);
    friend void RetireFileStream_nid_no_patch(FileStream*);
    friend std::optional<std::uint64_t> ReserveFileStreamReopen_nid_no_patch(FileStream*);
    friend void PublishFileStreamReopen_nid_no_patch(FileStream*, std::uint64_t);
    friend bool IsFileStreamInSnapshot_nid_no_patch(FileStream*, std::uint64_t);
    friend std::pair<FileStream*, std::shared_ptr<std::recursive_mutex>>
        PinNextFileStream_nid_no_patch(std::uint64_t&);
    friend void DetachFileStreamAliasesForNative_nid_no_patch(FileStream*, std::FILE*);
    friend void SynchronizeFileStreamAliases_nid_no_patch(FileStream*, std::FILE*, std::uint64_t);

    std::FILE* LoadHandleAtomic_nid_no_patch() const {
        return __atomic_load_n(const_cast<std::FILE* const*>(&_handle), __ATOMIC_ACQUIRE);
    }

    void StoreHandleAtomic_nid_no_patch(std::FILE* value) {
        __atomic_store_n(&_handle, value, __ATOMIC_RELEASE);
    }
    std::string bytesPushedBack;
    bool pushbackLive = false;
    signed char seekableCache = -1;

public:
    std::string& PushedBackBytes() { return bytesPushedBack; }
    bool PushbackLive() const { return pushbackLive; }
    void ClearPushback() {
        bytesPushedBack.clear();
        pushbackLive = false;
    }

    bool IsRegularFile() {
        if (seekableCache < 0) {
            struct stat status{};
            seekableCache = ::fstat(::fileno(GetHandle()), &status) == 0 && S_ISREG(status.st_mode) ? 1 : 0;
        }
        return seekableCache == 1;
    }

    std::int64_t TellSeekable() {
        if (!IsRegularFile()) return -1;
        return ::ftello(GetHandle());
    }

    void NotePushedBackByte(char byte, bool wasLive) {
        if (!wasLive) bytesPushedBack.clear();
        bytesPushedBack.push_back(byte);
        pushbackLive = true;
    }


    enum class Registration { Immediate, Deferred };

    explicit FileStream(std::FILE* handle, bool dynamic = false, Registration registration = Registration::Immediate)
        : _handle(handle), _dynamic(dynamic) {
        if (!_handle) throw std::runtime_error("FileStream: null handle");
        _guest.flags = handle == stdin ? 4 : handle == stdout || handle == stderr ? 8 : 0x10;
        const int descriptor = ::fileno(handle);
        _guest.descriptor = descriptor >= 0 && descriptor <= 32767 ? static_cast<std::int16_t>(descriptor) : -1;
        if (registration == Registration::Immediate) RegisterFileStream_nid_no_patch(this);
    }

    ~FileStream() {
        if (_registered_nid_no_patch) UnlinkFileStream_nid_no_patch(this);
    }

    void Register_nid_no_patch(std::shared_ptr<std::recursive_mutex> preallocatedGate = {}) {
        RegisterFileStream_nid_no_patch(this, std::move(preallocatedGate));
    }

    static std::recursive_mutex& RegistryMutex_nid_no_patch() { return FileStreamRegistryMutex_nid_no_patch(); }
    static FileStream* RegistryHead_nid_no_patch() { return FileStreamRegistryHead_nid_no_patch(); }
    FileStream* NextStream_nid_no_patch() const { return _nextStream_nid_no_patch; }
    std::FILE* RawHandle_nid_no_patch() const { return LoadHandleAtomic_nid_no_patch(); }
    std::shared_ptr<std::recursive_mutex> GatePtr_nid_no_patch() const { return _gate_nid_no_patch; }
    bool IsRetired_nid_no_patch() const { return _retired_nid_no_patch; }

    FileStream(const FileStream&) = delete;
    FileStream& operator=(const FileStream&) = delete;

    std::FILE* GetHandle() const {
        auto* h = LoadHandleAtomic_nid_no_patch();
        if (!h) throw std::runtime_error("FileStream: closed stream");
        return h;
    }

    bool IsOpen() const {
        return LoadHandleAtomic_nid_no_patch() != nullptr;
    }

    template <std::size_t N>
    static bool IsOpenInBytes(const std::byte (&raw)[N]) {
        static_assert(N == sizeof(FileStream), "raw must hold a complete FileStream");
        std::FILE* handle = nullptr;
        std::memcpy(&handle, raw + offsetof(FileStreamHostProbeLayout, handle), sizeof(handle));
        return handle != nullptr;
    }

    int Orientation(int mode) {
        if (mode == 0) return _orientation.load(std::memory_order_relaxed);
        int expected = 0;
        _orientation.compare_exchange_strong(expected, mode > 0 ? 1 : -1, std::memory_order_relaxed);
        return _orientation.load(std::memory_order_relaxed);
    }

    bool IsDynamic() const {
        return _dynamic;
    }

    GuestFilePrefix& GuestState() { return _guest; }
    bool IsHostStandard() const {
        auto* h = LoadHandleAtomic_nid_no_patch();
        return h == stdin || h == stdout || h == stderr;
    }

    void Detach() {
        _orientation.store(0, std::memory_order_relaxed);
        StoreHandleAtomic_nid_no_patch(nullptr);
        _guest.flags = 0;
        _guest.descriptor = -1;
        lowSurrogate = 0;
        pushedBack = 0;
        seekableCache = -1;
    }

    void RestoreHostStandard(std::FILE* stream, int kept) {
        const int error = errno;
        const bool restored = _handle || (std::freopen("/dev/null", stream == stdin ? "r" : "w", stream) && ::dup2(kept, ::fileno(stream)) >= 0);
        ::funlockfile(stream);
        ::close(kept);
        if (!restored) throw std::runtime_error("FileStream: cannot restore the host standard stream");
        errno = error;
    }

    void MarkRandomDevice() {
        randomDevice = true;
        _guest.descriptor = -1;
        lowSurrogate = 0;
        pushedBack = 0;
        seekableCache = -1;
    }

    bool IsRandomDevice() const {
        return randomDevice;
    }

    void MarkDirectory() {
        directory = true;
    }

    bool IsDirectory() const {
        return directory;
    }

    bool Adopt(std::FILE* handle) {
        _guest = {};
        ClearPushback();
        guestError = false;
        randomDevice = false;
        lowSurrogate = 0;
        pushedBack = 0;
        directory = false;
        seekableCache = -1;
        if (!handle) {
            StoreHandleAtomic_nid_no_patch(nullptr);
            return false;
        }
        _guest.flags = 0x10;
        const int descriptor = ::fileno(handle);
        _guest.descriptor = descriptor >= 0 && descriptor <= 32767 ? static_cast<std::int16_t>(descriptor) : -1;
        StoreHandleAtomic_nid_no_patch(handle);
        return true;
    }

    using NativeOpener = std::FILE* (*)(const std::filesystem::path&, const std::string&);

    bool Reopen(const std::filesystem::path& filename, const char* mode, [[maybe_unused]] NativeOpener open = nullptr,
        [[maybe_unused]] bool directoryStream = false) {
        auto* previous = LoadHandleAtomic_nid_no_patch();
        struct SynchronizeAliases {
            FileStream* source;
            std::FILE* members;
            std::uint64_t snapshot;
            ~SynchronizeAliases() { SynchronizeFileStreamAliases_nid_no_patch(source, members, snapshot); }
        } synchronizeAliases{this, previous, FileStreamRegistrySnapshot_nid_no_patch()};
        if (!previous) {
            if (!open || filename.empty()) {
                errno = ENOENT;
                return false;
            }
            std::unique_ptr<std::FILE, int (*)(std::FILE*)> replacement(open(filename, mode), std::fclose);
            if (!Adopt(replacement.get())) return false;
            replacement.release();
            _orientation.store(0, std::memory_order_relaxed);
            return true;
        }
        _guest = {};
        guestError = false;
        randomDevice = false;
        _orientation.store(0, std::memory_order_relaxed);
        lowSurrogate = 0;
        pushedBack = 0;
        seekableCache = -1;
        const int error = errno;
        try {
#ifndef __EMSCRIPTEN__
            if (::fileno(previous) == 1 && KeepHostStandardOutput_nid_no_patch() < 0) errno = error;
#endif
            if (::fileno(previous) == 2 && KeepHostStandardError_nid_no_patch() < 0) errno = error;
        } catch (const std::system_error&) {
            errno = error;
        }
        const ClosingDescriptor closing(previous, ::fileno(previous));
        const int kept = IsHostStandard() ? DuplicateHostDescriptor_nid_no_patch(::fileno(previous)) : -1;
        errno = error;
        if (kept >= 0) ::flockfile(previous);
        const bool standardNative = previous == stdin || previous == stdout || previous == stderr;
        const std::uint32_t explicitLocks = standardNative ? 0 : SuspendExplicitNativeLocks_nid_no_patch(previous);
        StoreHandleAtomic_nid_no_patch(std::freopen(filename.c_str(), mode, previous));
        if (auto* const reopened = LoadHandleAtomic_nid_no_patch()) ResumeExplicitNativeLocks_nid_no_patch(reopened, explicitLocks);
        else if (standardNative) ReleaseExplicitNativeLocks_nid_no_patch(previous);
        else DropIdleExplicitNativeLocks_nid_no_patch(previous);
        if (kept >= 0) RestoreHostStandard(previous, kept);
        return Adopt(LoadHandleAtomic_nid_no_patch());
    }
    void PublishStatus(bool endOfFile, bool error) {
        __atomic_store_n(&_guest.readRemaining, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&_guest.writeRemaining, 0, __ATOMIC_RELAXED);
        auto old = __atomic_load_n(&_guest.flags, __ATOMIC_RELAXED);
        std::int16_t next;
        do next = static_cast<std::int16_t>((old & ~0x60) | (endOfFile ? 0x20 : 0) | (error ? 0x40 : 0));
        while (!__atomic_compare_exchange_n(&_guest.flags, &old, next, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    }
    void DropFailedUnbufferedWrite() {
#ifdef __APPLE__
        auto* h = LoadHandleAtomic_nid_no_patch();
        if (h && (h->_flags & __SNBF) != 0) ::fpurge(h);
#endif
    }

    void SyncStatus() {
        pushbackLive = false;
        auto* h = LoadHandleAtomic_nid_no_patch();
        if (!h) return;
        PublishStatus(std::feof(h) != 0, std::ferror(h) != 0 || guestError);
    }

    void SyncUnlockedStatus() {
        pushbackLive = false;
        auto* h = LoadHandleAtomic_nid_no_patch();
        if (!h) return;
#if defined(__APPLE__)
        const bool endOfFile = feof_unlocked(h) != 0;
        const bool error = ferror_unlocked(h) != 0;
#else
        const bool endOfFile = feof_unlocked(h) != 0;
        const bool error = ferror_unlocked(h) != 0;
#endif
        PublishStatus(endOfFile, error || guestError);
    }

    bool SwitchToReading(bool reportMode = true) {
        ::flockfile(GetHandle());
        const bool switched = SwitchToReadingUnlocked(reportMode);
        ::funlockfile(GetHandle());
        return switched;
    }

    bool OpenForReading() {
#if defined(__GLIBC__)
        return ::__freadable(GetHandle()) != 0;
#elif defined(__APPLE__)
        return (GetHandle()->_flags & (__SRD | __SRW)) != 0;
#else
        return true;
#endif
    }

    bool OpenForWriting() {
#if defined(__GLIBC__)
        return ::__fwritable(GetHandle()) != 0;
#elif defined(__APPLE__)
        return (GetHandle()->_flags & (__SWR | __SRW)) != 0;
#else
        return true;
#endif
    }

    bool SwitchToReadingUnlocked(bool reportMode = true) {
#if defined(__GLIBC__)
        auto* native = GetHandle();
        if (!::__freadable(native)) {
            if (reportMode) errno = 9;
            guestError = true;
            SyncUnlockedStatus();
            return false;
        }
        if (!::__fwriting(native)) return true;
        const bool switched = ::_IO_switch_to_get_mode(native) == 0;
        SyncUnlockedStatus();
        return switched;
#elif defined(__APPLE__)
        if (!OpenForReading()) {
            if (reportMode) errno = 9;
            guestError = true;
            SyncUnlockedStatus();
            return false;
        }
        return true;
#else
        return true;
#endif
    }

    bool SwitchToWriting(bool reportMode = true) {
        return true;
    }

    bool SwitchToWritingUnlocked(bool reportMode = true) {
        return true;
    }

    int PushBack(int value) {
        return std::ungetc(value, GetHandle());
    }

    void KeepDirectoryReadError(bool failed) {
        if (failed && directory && (__atomic_load_n(&_guest.flags, __ATOMIC_RELAXED) & 0x40) != 0) errno = 21;
    }

    void SetError() {
        guestError = true;
        SyncStatus();
    }

    void ClearError() {
        auto* h = LoadHandleAtomic_nid_no_patch();
        if (!h) return;
        std::clearerr(h);
        guestError = false;
        SyncStatus();
    }

    char16_t TakeLowSurrogate() {
        if (pushedBack != 0) return 0;
        return std::exchange(lowSurrogate, char16_t{0});
    }

    void SetLowSurrogate(char16_t unit) {
        lowSurrogate = unit;
        pushedBack = 0;
        seekableCache = -1;
    }

    void NotePushback() {
        if (lowSurrogate != 0) ++pushedBack;
    }

    void NoteWideRead() {
        if (pushedBack != 0) --pushedBack;
    }

    int CloseNativeUnderGate_nid_no_patch() {
        auto* native = LoadHandleAtomic_nid_no_patch();
        if (!native) { errno = 9; return -1; }
        const ClosingDescriptor closing(native, ::fileno(native));
        StoreHandleAtomic_nid_no_patch(nullptr);
        _guest.flags = 0;
        _guest.descriptor = -1;
        _orientation.store(0, std::memory_order_relaxed);
        lowSurrogate = 0;
        pushedBack = 0;
        seekableCache = -1;
        DetachFileStreamAliasesForNative_nid_no_patch(this, native);
        return CloseNativeReleasingExplicitLocks_nid_no_patch(native);
    }

    int Close() {
        auto gate = PinFileStreamIfValid_nid_no_patch(this);
        if (!gate) { errno = 9; return -1; }
        struct PinGuard {
            FileStream* stream;
            ~PinGuard() { UnpinFileStream_nid_no_patch(stream); }
        } pinGuard{this};
        std::lock_guard<std::recursive_mutex> gateLock(*gate);
        if (!LoadHandleAtomic_nid_no_patch()) { errno = 9; return -1; }
        return CloseNativeUnderGate_nid_no_patch();
    }
};
static_assert(std::is_standard_layout_v<FileStream>);

inline std::FILE* GetStreamHandle(FileStream* stream) {
    if (!stream) throw std::runtime_error("FileStream: null stream");
    return stream->GetHandle();
}

inline std::FILE* GetNativeStream(FileStream* stream) {
    auto* handle = GetStreamHandle(stream);
    if (stream->IsRandomDevice()) throw std::runtime_error("FileStream: this function is not implemented on a /dev/random or /dev/urandom stream");
    return handle;
}

class FileStreamLease_nid_no_patch {
    FileStream* _stream;
    std::shared_ptr<std::recursive_mutex> _gate;
public:
    FileStreamLease_nid_no_patch(FileStream* stream, std::shared_ptr<std::recursive_mutex> gate)
        : _stream(stream), _gate(std::move(gate)) {}
    FileStreamLease_nid_no_patch(const FileStreamLease_nid_no_patch&) = delete;
    FileStreamLease_nid_no_patch& operator=(const FileStreamLease_nid_no_patch&) = delete;
    FileStreamLease_nid_no_patch(FileStreamLease_nid_no_patch&& other) noexcept
        : _stream(other._stream), _gate(std::move(other._gate)) { other._stream = nullptr; }
    FileStreamLease_nid_no_patch& operator=(FileStreamLease_nid_no_patch&&) = delete;
    ~FileStreamLease_nid_no_patch() {
        if (_stream) UnpinFileStream_nid_no_patch(_stream);
    }
    FileStream* Stream() const { return _stream; }
    const std::shared_ptr<std::recursive_mutex>& Gate() const { return _gate; }
    bool Valid() const { return _stream != nullptr && _gate != nullptr; }
};

inline FileStreamLease_nid_no_patch AcquireFileStreamLease_nid_no_patch(FileStream* stream, bool allowRetiredStatic = false) {
    auto gate = PinFileStreamIfValid_nid_no_patch(stream, allowRetiredStatic);
    FileStream* const pinned = gate ? stream : nullptr;
    return FileStreamLease_nid_no_patch(pinned, std::move(gate));
}

class FileStreamOperation_nid_no_patch {
    FileStreamLease_nid_no_patch _lease;
    std::unique_lock<std::recursive_mutex> _lock;
public:
    explicit FileStreamOperation_nid_no_patch(FileStream* stream)
        : _lease(AcquireFileStreamLease_nid_no_patch(stream, true)) {
        if (_lease.Valid()) _lock = std::unique_lock<std::recursive_mutex>(*_lease.Gate());
    }
    FileStreamOperation_nid_no_patch(const FileStreamOperation_nid_no_patch&) = delete;
    FileStreamOperation_nid_no_patch& operator=(const FileStreamOperation_nid_no_patch&) = delete;
    bool Valid() const { return _lease.Valid(); }
    bool Open() const { return Valid() && _lease.Stream()->IsOpen(); }
    void Require(const char* function) const {
        if (!Valid()) throw std::runtime_error(std::string(function) + ": null or closed stream");
    }
};

extern "C" {
extern FileStream* __stdinp_nid_postfix;
extern FileStream _Stdout_nid_postfix;
extern FileStream _Stderr_nid_postfix;
}

#endif
