#include <stdint.h>

void BenchCheck(const char* name, unsigned long long value);
void exit(int code);

static uint8_t buffer[96] __attribute__((aligned(64)));

__attribute__((noinline)) static void Put64(uint8_t* p, uint64_t v) { *(volatile uint64_t*)p = v; }
__attribute__((noinline)) static void Put32(uint8_t* p, uint32_t v) { *(volatile uint32_t*)p = v; }
__attribute__((noinline)) static void Put16(uint8_t* p, uint16_t v) { *(volatile uint16_t*)p = v; }
__attribute__((noinline)) static uint64_t Get64(const uint8_t* p) { return *(const volatile uint64_t*)p; }
__attribute__((noinline)) static int64_t Get32s(const uint8_t* p) { return *(const volatile int32_t*)p; }
__attribute__((noinline)) static uint64_t Get16(const uint8_t* p) { return *(const volatile uint16_t*)p; }
__attribute__((noinline)) static uint64_t Get64At(const uint8_t* p) { return *(const volatile uint64_t*)(p + 0x14); }
__attribute__((noinline)) static void Put64At(uint8_t* p, uint64_t v) { *(volatile uint64_t*)(p + 0x14) = v; }

void _start(void* block) {
    uint64_t digest = 0xcbf29ce484222325ull;
    for (int offset = 0; offset < 32; ++offset) {
        uint64_t value = 0x0123456789abcdefull * (offset + 1);
        Put64(buffer + offset, value);
        digest = (digest ^ Get64(buffer + offset)) * 0x100000001b3ull;
        Put32(buffer + offset + 8, (uint32_t)(value >> 7) | 0x80000000u);
        digest = (digest ^ (uint64_t)Get32s(buffer + offset + 8)) * 0x100000001b3ull;
        Put16(buffer + offset + 3, (uint16_t)value);
        digest = (digest ^ Get16(buffer + offset + 3)) * 0x100000001b3ull;
        Put64At(buffer + offset, ~value);
        digest = (digest ^ Get64At(buffer + offset)) * 0x100000001b3ull;
    }
    for (int i = 0; i < 96; ++i) digest = (digest ^ buffer[i]) * 0x100000001b3ull;
    BenchCheck("misaligned", digest);
    exit(0);
}

#ifdef HOST_REFERENCE
int main(void) {
    _start(0);
}
#endif
