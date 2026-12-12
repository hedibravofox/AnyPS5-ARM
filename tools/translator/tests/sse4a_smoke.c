#include <stdint.h>
void BenchCheck(const char* name, unsigned long long value);
void exit(int code);
static uint64_t state = 0x1234567890abcdefull;
static uint64_t Random(void) { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state; }
static uint64_t Extract(uint64_t value, unsigned length, unsigned index) {
    unsigned width = length == 0 ? 64 : length;
    uint64_t mask = width == 64 ? ~0ull : ((1ull << width) - 1);
    return (value >> index) & mask;
}
void _start(void* block) {
    (void)block;
    unsigned bad = 0;
    for (int i = 0; i < 1000; ++i) {
        uint64_t v = Random();
        typedef long long v2 __attribute__((vector_size(16)));
        v2 x = {(long long)v, 0};
        __asm__("extrq $0x18, $0x0, %0" : "+x"(x));
        bad += (uint64_t)x[0] != Extract(v, 0, 0x18);
        v2 y = {(long long)v, 0};
        __asm__("extrq $0x10, $0x8, %0" : "+x"(y));
        bad += (uint64_t)y[0] != Extract(v, 8, 0x10);
        uint64_t w = Random();
        v2 d = {(long long)v, 0}, s = {(long long)w, 0};
        __asm__("insertq $0xc, $0x14, %1, %0" : "+x"(d) : "x"(s));
        uint64_t mask = ((1ull << 0x14) - 1) << 0xc;
        bad += (uint64_t)d[0] != ((v & ~mask) | ((w << 0xc) & mask));
    }
    BenchCheck("sse4a_mismatches", bad);
    exit(0);
}
