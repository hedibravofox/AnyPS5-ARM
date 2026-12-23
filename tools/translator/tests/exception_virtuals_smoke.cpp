#include "guest_heap.hpp"
#include "guest_signals.hpp"

extern "C" {
int strcmp(const char* left, const char* right);
size_t strlen(const char* text);
}

struct String {
    uint64_t reserved;
    union {
        char buffer[16];
        char* pointer;
    };
    uint64_t size, capacity;
    const char* text() const { return capacity <= 15 ? buffer : pointer; }
};

struct Category;

struct ErrorCode {
    int reserved, value;
    const Category* category;
};

namespace std {

class exception {
public:
    exception() noexcept;
    virtual ~exception();
    virtual const char* what() const noexcept;
    virtual void _Doraise() const;
    void _Raise() const;
    static void (*_Set_raise_handler(void (*handler)(const exception&)))(const exception&);
};

class bad_alloc : public exception {
public:
    bad_alloc() noexcept;
    ~bad_alloc() override;
    void _Doraise() const override;
};

class bad_typeid : public exception {
public:
    bad_typeid() noexcept;
    ~bad_typeid() override;
    void _Doraise() const override;
};

class bad_exception : public exception {
public:
    ~bad_exception() override;
    void _Doraise() const override;
};

class runtime_error : public exception {
public:
    explicit runtime_error(const char* message);
    ~runtime_error() override;
    const char* message;
};

class system_error : public runtime_error {
public:
    ~system_error() override;
    void _Doraise() const override;
    ErrorCode code;
};

class future_error : public exception {
public:
    ~future_error() override;
    const char* what() const noexcept override;
    void _Doraise() const override;
    String text;
    ErrorCode code;
};

[[noreturn]] void _Throw_Cpp_error(int code);
const char* _Syserror_map(int value);
const Category* future_category();
const Category* generic_category();

}

void* operator new(size_t bytes);
inline void* operator new(size_t, void* place) noexcept { return place; }
void operator delete(void* pointer) noexcept;

extern "C" {
extern const void* const BadAllocTable[] asm("_ZTVSt9bad_alloc");
extern const void* const BadTypeidTable[] asm("_ZTVSt10bad_typeid");
extern const void* const ExceptionTable[] asm("_ZTVSt9exception");
extern const void* const SystemErrorTable[] asm("_ZTVSt12system_error");
extern const void* const FutureErrorTable[] asm("_ZTVSt12future_error");
extern const void* const BadVariantAccessTable[] asm("_ZTVSt18bad_variant_access");
void BadExceptionDoraise(const void* object) asm("_ZNKSt13bad_exception8_DoraiseEv");
const char* BadVariantAccessWhat(const void* object) asm("_ZNKSt18bad_variant_access4whatEv");
String* FutureCategoryMessage(String* result, const Category* category, int value) asm("_ZNKSt22_Future_error_category7messageEi");
}

static const void* TableOf(const void* object) {
    return *static_cast<const void* const*>(object);
}

static const char* TypeName(const void* object) {
    const auto* type = static_cast<const void* const*>(TableOf(object))[-1];
    return static_cast<const char* const*>(type)[1];
}

template<class Error>
static void CheckPlainDoraise(const void* const* table, const char* name, const char* message) {
    const void* storage[2] = {table + 2, nullptr};
    const auto& source = *reinterpret_cast<const Error*>(storage);
    int caught = 0;
    try {
        source.Error::_Doraise();
    } catch (const std::exception& error) {
        ++caught;
        Require(&error != &source && TableOf(&error) == table + 2);
        Require(strcmp(TypeName(&error), name) == 0 && strcmp(error.what(), message) == 0);
    }
    try {
        source.Error::_Doraise();
    } catch (const Error& error) {
        ++caught;
        Require(TableOf(&error) == table + 2);
    }
    Require(caught == 2);
}

static void CheckBadExceptionDoraise() {
    const void* source[2] = {ExceptionTable + 2, nullptr};
    bool caught = false;
    try {
        BadExceptionDoraise(source);
    } catch (const std::bad_alloc&) {
    } catch (const std::exception& error) {
        caught = strcmp(TypeName(&error), "St13bad_exception") == 0 && strcmp(error.what(), "bad exception") == 0;
    }
    Require(caught);
}

static void CheckBadVariantAccessWhat() {
    const void* storage[2] = {BadVariantAccessTable + 2, nullptr};
    const auto& object = *reinterpret_cast<const std::exception*>(storage);
    Require(strcmp(BadVariantAccessWhat(storage), "bad_variant_access") == 0 && object.what() == BadVariantAccessWhat(storage));
}

struct FutureError {
    const void* table = FutureErrorTable + 2;
    String text = {0, {}, 0, 15};
    ErrorCode code;
    explicit FutureError(int value) : code {0x12345678, value, std::future_category()} {}
    const std::future_error& error() const { return *reinterpret_cast<const std::future_error*>(this); }
};

static void CheckFutureErrorWhat() {
    const struct { int value; const char* text; } expected[] = {
        {1, "broken promise"}, {2, "future already retrieved"}, {3, "promise already satisfied"}, {4, "no state"}};
    for (const auto& entry : expected) {
        const FutureError object(entry.value);
        const char* text = object.error().std::future_error::what();
        Require(text != nullptr && strcmp(text, entry.text) == 0);
        const std::exception* volatile base = &object.error();
        Require(base->what() == text);
    }
    static const int unknown[] = {0, 5, 22, -1};
    for (const int value : unknown) Require(FutureError(value).error().std::future_error::what() == nullptr);
}

static void CheckFutureErrorDoraise() {
    FutureError source(3);
    source.text.capacity = 31;
    source.text.size = 25;
    source.text.pointer = static_cast<char*>(operator new(32));
    memcpy(source.text.pointer, "promise already satisfied", 26);
    int caught = 0;
    try {
        source.error().std::future_error::_Doraise();
    } catch (const std::future_error& error) {
        ++caught;
        Require(&error != &source.error() && TableOf(&error) == FutureErrorTable + 2 && strcmp(TypeName(&error), "St12future_error") == 0);
        Require(error.code.reserved == source.code.reserved && error.code.value == 3 && error.code.category == source.code.category);
        Require(error.text.size == 25 && error.text.capacity == 31 && error.text.pointer != source.text.pointer);
        Require(strcmp(error.text.pointer, "promise already satisfied") == 0 && strcmp(error.what(), "promise already satisfied") == 0);
    }
    Require(strcmp(source.text.pointer, "promise already satisfied") == 0);
    operator delete(source.text.pointer);

    FutureError small(4);
    small.text.size = 2;
    memcpy(small.text.buffer, "ns", 3);
    try {
        const std::exception* volatile object = &small.error();
        object->_Doraise();
    } catch (const std::future_error& error) {
        ++caught;
        Require(error.code.value == 4 && error.text.size == 2 && error.text.capacity == 15);
        Require(strcmp(error.text.buffer, "ns") == 0 && strcmp(error.what(), "no state") == 0);
    }
    Require(caught == 2);
}

static void CheckMessage(int value, const char* expected) {
    String result;
    __builtin_memset(&result, 0xcd, sizeof(result));
    Require(FutureCategoryMessage(&result, std::future_category(), value) == &result);
    const auto length = strlen(expected);
    Require(result.reserved == 0 && result.size == length && (result.capacity & 15) == 15);
    Require(memcmp(result.text(), expected, length + 1) == 0);
    if (result.capacity > 15) operator delete(result.pointer);
}

static void CheckFutureCategoryMessage() {
    CheckMessage(1, "broken promise");
    CheckMessage(2, "future already retrieved");
    CheckMessage(3, "promise already satisfied");
    CheckMessage(4, "no state");
    static const int others[] = {0, 5, 22, 99};
    for (const int value : others) {
        const char* generic = std::_Syserror_map(value);
        CheckMessage(value, generic ? generic : "unknown error");
    }
}

static void CheckSystemErrorDoraise() {
    int caught = 0;
    try {
        std::_Throw_Cpp_error(4);
    } catch (const std::system_error& first) {
        try {
            first.std::system_error::_Doraise();
        } catch (const std::system_error& second) {
            ++caught;
            Require(&second != &first && TableOf(&second) == SystemErrorTable + 2 && strcmp(TypeName(&second), "St12system_error") == 0);
            Require(second.message == first.message && strcmp(second.what(), first.what()) == 0);
            Require(second.code.value == first.code.value && second.code.category == first.code.category);
        }
        Require(first.what()[0] != 0);
    }
    Require(caught == 1);

    struct {
        const void* table;
        const char* message;
        ErrorCode code;
    } custom = {};
    auto& error = *reinterpret_cast<std::runtime_error*>(&custom);
    ::new (&error) std::runtime_error("custom failure");
    custom.table = SystemErrorTable + 2;
    custom.code = {0, 22, std::generic_category()};
    auto& system = *reinterpret_cast<std::system_error*>(&custom);
    try {
        system.std::system_error::_Doraise();
    } catch (const std::runtime_error& thrown) {
        ++caught;
        Require(strcmp(TypeName(&thrown), "St12system_error") == 0 && strcmp(thrown.what(), "custom failure") == 0);
        Require(static_cast<const std::system_error&>(thrown).code.value == 22);
        Require(static_cast<const std::system_error&>(thrown).code.category == custom.code.category);
    }
    Require(caught == 2);
    system.std::system_error::~system_error();
    Require(custom.message == nullptr);
}

static const std::exception* raised = nullptr;
static int raises = 0;

static void RecordRaise(const std::exception& error) {
    raised = &error;
    ++raises;
}

static void OtherRaise(const std::exception&) {}

static bool RaiseIsCaught(const std::exception& error) {
    try {
        error._Raise();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

static void CheckSetRaiseHandler() {
    Require(std::exception::_Set_raise_handler(RecordRaise) == nullptr);
    std::exception object;
    Require(RaiseIsCaught(object) && raises == 1 && raised == &object);
    Require(std::exception::_Set_raise_handler(OtherRaise) == RecordRaise);
    Require(std::exception::_Set_raise_handler(nullptr) == OtherRaise);
    Require(RaiseIsCaught(object) && raises == 1);
}

extern "C" [[noreturn]] void _start(void*) {
    CheckPlainDoraise<std::bad_alloc>(BadAllocTable, "St9bad_alloc", "bad allocation");
    CheckPlainDoraise<std::bad_typeid>(BadTypeidTable, "St10bad_typeid", "std::bad_typeid");
    CheckBadExceptionDoraise();
    CheckBadVariantAccessWhat();
    CheckFutureErrorWhat();
    CheckFutureErrorDoraise();
    CheckFutureCategoryMessage();
    CheckSystemErrorDoraise();
    CheckSetRaiseHandler();
    exit(0);
}
