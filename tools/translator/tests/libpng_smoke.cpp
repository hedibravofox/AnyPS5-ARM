#include "guest_heap.hpp"
#include "guest_signals.hpp"

using Png = void;
using Info = void;
using ReadWrite = void (*)(Png*, unsigned char*, size_t);
using Report = void (*)(Png*, const char*);
using Allocator = void* (*)(Png*, size_t);
using Releaser = void (*)(Png*, void*);

extern "C" {
void* malloc(size_t bytes);
void free(void* pointer);
const char* png_get_libpng_ver(const Png* png);
Png* png_create_read_struct_2(const char* version, void* errorPointer, Report error, Report warning, void* memoryPointer, Allocator allocate, Releaser release);
Png* png_create_write_struct_2(const char* version, void* errorPointer, Report error, Report warning, void* memoryPointer, Allocator allocate, Releaser release);
Info* png_create_info_struct(const Png* png);
void png_destroy_read_struct(Png** png, Info** info, Info** end);
void png_destroy_write_struct(Png** png, Info** info);
void* png_get_io_ptr(const Png* png);
void png_set_read_fn(Png* png, void* pointer, ReadWrite read);
void png_set_write_fn(Png* png, void* pointer, ReadWrite write, void (*flush)(Png*));
void png_set_IHDR(const Png* png, Info* info, uint32_t width, uint32_t height, int depth, int color, int interlace, int compression, int filter);
void png_write_info(Png* png, const Info* info);
void png_write_row(Png* png, const unsigned char* row);
void png_write_end(Png* png, Info* info);
void png_read_info(Png* png, Info* info);
void png_read_row(Png* png, unsigned char* row, unsigned char* display);
void png_read_end(Png* png, Info* info);
[[noreturn]] void png_error(const Png* png, const char* message);
[[noreturn]] void png_longjmp(const Png* png, int value);
uint64_t (*png_set_longjmp_fn(Png* png, void (*jump)(uint64_t*, int), size_t bytes))[12];
}

constexpr uint32_t Width = 5, Height = 4;
constexpr size_t JumpBytes = 12 * sizeof(uint64_t);

struct Stream {
    unsigned char bytes[1024];
    size_t size, offset;
};


static int errors = 0;
static bool failRelease = false, abandonAllocation = false;
static uint64_t abandoned[12];

static void Write(Png* png, unsigned char* data, size_t size) {
    auto& stream = *static_cast<Stream*>(png_get_io_ptr(png));
    Require(size <= sizeof(stream.bytes) - stream.size);
    memcpy(stream.bytes + stream.size, data, size);
    stream.size += size;
}

static void Flush(Png*) {}

static void Read(Png* png, unsigned char* data, size_t size) {
    auto& stream = *static_cast<Stream*>(png_get_io_ptr(png));
    if (size > stream.size - stream.offset) png_error(png, "short input");
    memcpy(data, stream.bytes + stream.offset, size);
    stream.offset += size;
}

static void OnError(Png* png, const char*) {
    ++errors;
    png_longjmp(png, 7);
}

static void OnWarning(Png*, const char*) {}

static void* Allocate(Png*, size_t size) {
    if (abandonAllocation) {
        abandonAllocation = false;
        longjmp(abandoned, 3);
    }
    return malloc(size);
}

static void Release(Png* png, void* pointer) {
    if (failRelease) {
        failRelease = false;
        png_error(png, "release failed");
    }
    free(pointer);
}

static Png* Reader() {
    Png* png = png_create_read_struct_2(png_get_libpng_ver(nullptr), nullptr, OnError, OnWarning, nullptr, Allocate, Release);
    Require(png != nullptr);
    return png;
}

static Png* Writer() {
    Png* png = png_create_write_struct_2(png_get_libpng_ver(nullptr), nullptr, OnError, OnWarning, nullptr, Allocate, Release);
    Require(png != nullptr);
    return png;
}

static void Row(unsigned char* row, uint32_t y) {
    for (uint32_t x = 0; x < Width * 3; ++x) row[x] = static_cast<unsigned char>(y * 40 + x * 7);
}

static void Encode(Stream& stream) {
    Png* png = Writer();
    Info* info = png_create_info_struct(png);
    png_set_write_fn(png, &stream, Write, Flush);
    png_set_IHDR(png, info, Width, Height, 8, 2, 0, 0, 0);
    png_write_info(png, info);
    unsigned char row[Width * 3];
    for (uint32_t y = 0; y < Height; ++y) {
        Row(row, y);
        png_write_row(png, row);
    }
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    Require(png == nullptr && info == nullptr);
}

[[gnu::noinline]] static int Decode(Stream stream, size_t size) {
    stream.size = size;
    Png* png = Reader();
    Info* info = png_create_info_struct(png);
    png_set_read_fn(png, &stream, Read);
    auto* environment = png_set_longjmp_fn(png, longjmp, JumpBytes);
    Require(environment != nullptr && png_set_longjmp_fn(png, longjmp, JumpBytes) == environment);
    Require(png_set_longjmp_fn(png, longjmp, 2 * JumpBytes) == nullptr);
    Png* volatile keptPng = png;
    Info* volatile keptInfo = info;
    const int jumped = setjmp(*environment);
    if (jumped == 0) {
        png_read_info(png, info);
        unsigned char row[Width * 3], expected[Width * 3];
        for (uint32_t y = 0; y < Height; ++y) {
            png_read_row(png, row, nullptr);
            Row(expected, y);
            Require(memcmp(row, expected, sizeof(row)) == 0);
        }
        png_read_end(png, nullptr);
    }
    png = keptPng;
    info = keptInfo;
    png_destroy_read_struct(&png, &info, nullptr);
    Require(png == nullptr && info == nullptr);
    return jumped;
}

static void CheckTeardownError() {
    Png* png = Reader();
    Info* info = png_create_info_struct(png);
    auto* environment = png_set_longjmp_fn(png, longjmp, JumpBytes);
    Require(environment != nullptr);
    Png** volatile keptPng = &png;
    Info** volatile keptInfo = &info;
    const int jumped = setjmp(*environment);
    if (jumped == 0) {
        failRelease = true;
        png_destroy_read_struct(&png, &info, nullptr);
        Require(false);
    }
    Require(jumped == 7);
    png_destroy_read_struct(keptPng, keptInfo, nullptr);
    Require(*keptPng == nullptr);
}

static void CheckAbandonedRegistration() {
    Png* png = Writer();
    Png* volatile kept = png;
    const int jumped = setjmp(abandoned);
    if (jumped == 0) {
        abandonAllocation = true;
        png_set_longjmp_fn(png, longjmp, 512);
        Require(false);
    }
    Require(jumped == 3);
    png = kept;
    Require(png_set_longjmp_fn(png, longjmp, JumpBytes) != nullptr);
    png_destroy_write_struct(&png, nullptr);
    Require(png == nullptr);
}

extern "C" [[noreturn]] void _start(void*) {
    static Stream stream;
    Encode(stream);
    Require(stream.size > 60 && errors == 0);
    Require(Decode(stream, stream.size) == 0 && errors == 0);
    for (int round = 1; round <= 100; ++round) Require(Decode(stream, 40) == 7 && errors == round);
    CheckTeardownError();
    CheckAbandonedRegistration();
    Require(errors == 101);
    exit(0);
}
