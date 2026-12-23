#include "guest_signals.hpp"

namespace std {

namespace __exception_ptr {

class exception_ptr {
public:
    explicit exception_ptr(void* exception) noexcept;
    exception_ptr(const exception_ptr& other) noexcept : object(other.object) { _M_addref(); }
    ~exception_ptr() { if (object) _M_release(); }
    void _M_addref() noexcept;
    void _M_release() noexcept;
    void* _M_get() const noexcept;

private:
    void* object;
};

}

class exception_ptr {
public:
    exception_ptr(const exception_ptr& other) noexcept;
    ~exception_ptr();
    void* object;
};

__exception_ptr::exception_ptr current_exception() noexcept;
[[noreturn]] void rethrow_exception(__exception_ptr::exception_ptr exception);
[[noreturn]] void rethrow_exception(exception_ptr exception);

}

using Pointer = std::__exception_ptr::exception_ptr;

static int destroyed = 0;

struct Counted {
    int value;
    explicit Counted(int initial) : value(initial) {}
    Counted(const Counted& other) : value(other.value) {}
    ~Counted() { ++destroyed; }
};

struct Shared {
    alignas(void*) char bytes[sizeof(void*)];
    std::exception_ptr& pointer() { return *reinterpret_cast<std::exception_ptr*>(bytes); }
};

template<class Held>
[[gnu::noinline]] static bool RethrowsSame(const Held& pointer, const void* object, int expected) {
    try {
        std::rethrow_exception(pointer);
    } catch (const Counted& caught) {
        return &caught == object && caught.value == expected;
    }
    return false;
}

[[gnu::noinline]] static int RethrownInt(const Pointer& pointer) {
    try {
        std::rethrow_exception(pointer);
    } catch (int value) {
        return value;
    }
    return -1;
}

static void CheckCurrentException() {
    destroyed = 0;
    Require(std::current_exception()._M_get() == nullptr);
    alignas(Pointer) char storage[sizeof(Pointer)];
    Pointer* kept = nullptr;
    void* object = nullptr;
    try {
        throw Counted(99);
    } catch (const Counted& caught) {
        object = const_cast<Counted*>(&caught);
        Pointer captured = std::current_exception();
        Require(captured._M_get() == object);
        kept = reinterpret_cast<Pointer*>(storage);
        ::memcpy(storage, &captured, sizeof(captured));
        kept->_M_addref();
    }
    Require(destroyed == 0 && kept->_M_get() == object);
    Require(std::current_exception()._M_get() == nullptr);
    {
        Pointer copy(object);
        Require(copy._M_get() == object);
        kept->_M_release();
        Require(kept->_M_get() == nullptr && destroyed == 0);
        for (int round = 0; round < 3; ++round) Require(RethrowsSame(copy, object, 99) && destroyed == 0);
    }
    Require(destroyed == 1);
}

static void CheckNestedCatch() {
    destroyed = 0;
    try {
        throw Counted(1);
    } catch (const Counted& outer) {
        try {
            throw Counted(2);
        } catch (const Counted& inner) {
            Require(std::current_exception()._M_get() == &inner && inner.value == 2);
        }
        Require(destroyed == 1 && std::current_exception()._M_get() == &outer && outer.value == 1);
    }
    Require(destroyed == 2);
}

static void CheckInt() {
    Pointer pointer(nullptr);
    try {
        throw 42;
    } catch (int) {
        Pointer captured = std::current_exception();
        captured._M_addref();
        ::memcpy(static_cast<void*>(&pointer), &captured, sizeof(pointer));
    }
    Require(RethrownInt(pointer) == 42 && RethrownInt(pointer) == 42);
}

static void CheckLibcxxPointer() {
    destroyed = 0;
    Shared empty = {};
    {
        std::exception_ptr copy(empty.pointer());
        Require(copy.object == nullptr);
    }
    Shared owner = {};
    try {
        throw Counted(37);
    } catch (const Counted&) {
        Pointer captured = std::current_exception();
        captured._M_addref();
        ::memcpy(owner.bytes, &captured, sizeof(captured));
    }
    void* object = owner.pointer().object;
    {
        std::exception_ptr copy(owner.pointer());
        Require(copy.object == object && RethrowsSame(copy, object, 37));
        owner.pointer().~exception_ptr();
        Require(destroyed == 0);
        for (int round = 0; round < 3; ++round) Require(RethrowsSame(copy, object, 37) && destroyed == 0);
    }
    Require(destroyed == 1);
}

static void CheckAll() {
    CheckCurrentException();
    CheckNestedCatch();
    CheckInt();
    CheckLibcxxPointer();
}

extern "C" [[noreturn]] void _start(void*) {
    CheckAll();
    OnOtherThread(CheckAll);
    exit(0);
}
