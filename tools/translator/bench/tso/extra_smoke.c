#include <stdint.h>

void BenchCheck(const char* name, unsigned long long value);
void exit(int code);

static uint64_t state = 0x9e3779b97f4a7c15ull;
static uint64_t digest = 0xcbf29ce484222325ull;

static uint64_t Random(void) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

static uint64_t Edge(void) {
    static const uint64_t edges[] = {0, 1, 0x7f, 0x80, 0xff, 0x7fffffff, 0x80000000, 0xffffffff, 0x7fffffffffffffffull, 0x8000000000000000ull, ~0ull};
    uint64_t pick = Random();
    return (pick & 3) == 0 ? edges[(pick >> 8) % 11] : Random();
}

static void Mix(uint64_t value) {
    digest = (digest ^ value) * 0x100000001b3ull;
    digest ^= digest >> 29;
}

static void Report(const char* name) {
    BenchCheck(name, digest);
    digest = 0xcbf29ce484222325ull;
}

enum { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, OF = 2048, ARITH = CF | PF | AF | ZF | SF | OF };

#define BINARY(name, op, mask)                                                                                   \
    static void name(void) {                                                                                     \
        for (int i = 0; i < 4000; ++i) {                                                                         \
            uint64_t a = Edge(), b = Edge(), flags = (Random() & ARITH) | 2;                                     \
            uint64_t a32 = a;                                                                                    \
            __asm__("pushq %[f]\n\tpopfq\n\t" op " %[b], %[a]\n\tpushfq\n\tpopq %[f]"                            \
                    : [a] "+r"(a), [f] "+r"(flags) : [b] "r"(b) : "cc");                                         \
            Mix(a);                                                                                              \
            Mix(flags & (mask));                                                                                 \
            flags = (Random() & ARITH) | 2;                                                                      \
            uint32_t x = (uint32_t)a32, y = (uint32_t)b;                                                         \
            __asm__("pushq %[f]\n\tpopfq\n\t" op " %[y], %[x]\n\tpushfq\n\tpopq %[f]"                            \
                    : [x] "+r"(x), [f] "+r"(flags) : [y] "r"(y) : "cc");                                         \
            Mix(x);                                                                                              \
            Mix(flags & (mask));                                                                                 \
        }                                                                                                        \
        Report(#name);                                                                                           \
    }

#ifdef HOST_REFERENCE
#define CARRY_MODEL(name, flagBit)                                                                               \
    static void name(void) {                                                                                     \
        for (int i = 0; i < 4000; ++i) {                                                                         \
            uint64_t a = Edge(), b = Edge(), flags = (Random() & ARITH) | 2;                                     \
            uint64_t a32 = a;                                                                                    \
            uint64_t carry = (flags & (flagBit)) != 0;                                                           \
            unsigned __int128 wide = (unsigned __int128)a + b + carry;                                           \
            a = (uint64_t)wide;                                                                                  \
            flags = (flags & ~(uint64_t)(flagBit)) | ((wide >> 64) ? (flagBit) : 0);                             \
            Mix(a);                                                                                              \
            Mix(flags & (CF | OF));                                                                              \
            flags = (Random() & ARITH) | 2;                                                                      \
            uint32_t x = (uint32_t)a32, y = (uint32_t)b;                                                         \
            carry = (flags & (flagBit)) != 0;                                                                    \
            uint64_t narrow = (uint64_t)x + y + carry;                                                           \
            x = (uint32_t)narrow;                                                                                \
            flags = (flags & ~(uint64_t)(flagBit)) | ((narrow >> 32) ? (flagBit) : 0);                           \
            Mix(x);                                                                                              \
            Mix(flags & (CF | OF));                                                                              \
        }                                                                                                        \
        Report(#name);                                                                                           \
    }
CARRY_MODEL(Adcx, CF)
CARRY_MODEL(Adox, OF)
#else
BINARY(Adcx, "adcx", CF | OF)
BINARY(Adox, "adox", CF | OF)
#endif

#define SHIFT_DOUBLE(name, op)                                                                                   \
    static void name(void) {                                                                                     \
        for (int i = 0; i < 4000; ++i) {                                                                         \
            uint64_t a = Edge(), b = Edge(), flags = (Random() & ARITH) | 2;                                     \
            uint8_t count = (uint8_t)(Random() % 70);                                                            \
            uint64_t mask = CF | ZF | SF | PF | ((count & 63) == 1 ? OF : 0);                                    \
            __asm__("pushq %[f]\n\tpopfq\n\t" op " %%cl, %[b], %[a]\n\tpushfq\n\tpopq %[f]"                      \
                    : [a] "+r"(a), [f] "+r"(flags) : [b] "r"(b), "c"(count) : "cc");                             \
            Mix(a);                                                                                              \
            Mix(flags & ((count & 63) ? mask : ARITH));                                                          \
            uint32_t x = (uint32_t)Edge(), y = (uint32_t)Edge();                                                 \
            flags = (Random() & ARITH) | 2;                                                                      \
            mask = CF | ZF | SF | PF | ((count & 31) == 1 ? OF : 0);                                             \
            __asm__("pushq %[f]\n\tpopfq\n\t" op " %%cl, %[y], %[x]\n\tpushfq\n\tpopq %[f]"                      \
                    : [x] "+r"(x), [f] "+r"(flags) : [y] "r"(y), "c"(count) : "cc");                             \
            Mix(x);                                                                                              \
            Mix(flags & ((count & 31) ? mask : ARITH));                                                          \
        }                                                                                                        \
        Report(#name);                                                                                           \
    }

SHIFT_DOUBLE(Shld, "shld")
SHIFT_DOUBLE(Shrd, "shrd")

#define ROTATE_CARRY(name, op)                                                                                   \
    static void name(void) {                                                                                     \
        for (int i = 0; i < 4000; ++i) {                                                                         \
            uint64_t a = Edge(), flags = (Random() & ARITH) | 2;                                                 \
            uint8_t count = (uint8_t)(Random() % 70);                                                            \
            __asm__("pushq %[f]\n\tpopfq\n\t" op " %%cl, %[a]\n\tpushfq\n\tpopq %[f]"                            \
                    : [a] "+r"(a), [f] "+r"(flags) : "c"(count) : "cc");                                         \
            Mix(a);                                                                                              \
            Mix(flags & ((count & 63) == 1 ? CF | OF : CF));                                                     \
            uint32_t x = (uint32_t)Edge();                                                                       \
            flags = (Random() & ARITH) | 2;                                                                      \
            __asm__("pushq %[f]\n\tpopfq\n\t" op " %%cl, %[x]\n\tpushfq\n\tpopq %[f]"                            \
                    : [x] "+r"(x), [f] "+r"(flags) : "c"(count) : "cc");                                         \
            Mix(x);                                                                                              \
            Mix(flags & ((count & 31) == 1 ? CF | OF : CF));                                                     \
            a = Edge();                                                                                          \
            flags = (Random() & ARITH) | 2;                                                                      \
            __asm__("pushq %[f]\n\tpopfq\n\t" op " $1, %[a]\n\tpushfq\n\tpopq %[f]"                              \
                    : [a] "+r"(a), [f] "+r"(flags) : : "cc");                                                    \
            Mix(a);                                                                                              \
            Mix(flags & (CF | OF));                                                                              \
        }                                                                                                        \
        Report(#name);                                                                                           \
    }

ROTATE_CARRY(Rcl, "rcl")
ROTATE_CARRY(Rcr, "rcr")

static void FlagsTransfer(void) {
    for (int i = 0; i < 4000; ++i) {
        uint64_t flags = (Random() & ARITH) | 2, ah = 0;
        __asm__("pushq %[f]\n\tpopfq\n\tlahf\n\tmovq %%rax, %[h]" : [f] "+r"(flags), [h] "=r"(ah) : : "rax", "cc");
        ah = (ah >> 8) & 0xff;
        Mix(ah);
        uint64_t value = Random() & 0xff00, out = 0;
        __asm__("movq %[v], %%rax\n\tsahf\n\tpushfq\n\tpopq %[o]" : [o] "=r"(out) : [v] "r"(value) : "rax", "cc");
        Mix(out & (CF | PF | AF | ZF | SF));
    }
    Report("FlagsTransfer");
}

static void Strings(void) {
    static char text[256];
    for (int i = 0; i < 256; ++i) text[i] = (char)('a' + (Random() % 6));
    for (int i = 0; i < 2000; ++i) {
        uint64_t start = Random() % 200, length = Random() % 50;
        char wanted = (char)('a' + (Random() % 6));
        const char* p = text + start;
        uint64_t count = length;
        uint64_t flags = 0;
        __asm__("cld\n\trepne scasb\n\tpushfq\n\tpopq %[f]" : "+D"(p), "+c"(count), [f] "=r"(flags) : "a"(wanted) : "cc", "memory");
        Mix((uint64_t)(p - text));
        Mix(count);
        Mix(length ? flags & (ZF | CF | SF) : 0);
        const char* q = text + Random() % 200;
        const char* r = text + Random() % 200;
        count = Random() % 8;
        __asm__("cld\n\txorl %%eax, %%eax\n\trepe cmpsb\n\tpushfq\n\tpopq %[f]" : "+S"(q), "+D"(r), "+c"(count), [f] "=r"(flags) : : "rax", "cc", "memory");
        Mix((uint64_t)(q - text));
        Mix(count);
        Mix(flags & (ZF | CF | SF));
        const char* s = text + Random() % 200;
        uint64_t loaded = 0;
        __asm__("cld\n\tlodsq\n\tlodsb" : "+S"(s), "+a"(loaded) : : "memory");
        Mix((uint64_t)(s - text));
        Mix(loaded);
    }
    Report("Strings");
}

static void Cmpxchg16b(void) {
    static __attribute__((aligned(16))) uint64_t storage[2];
    uint64_t* volatile indirect = storage;
    uint64_t* cell = indirect;
    for (int i = 0; i < 2000; ++i) {
        cell[0] = Random();
        cell[1] = Random();
        uint64_t lo = (Random() & 1) ? cell[0] : Random(), hi = (Random() & 1) ? cell[1] : Random();
        uint64_t newLo = Random(), newHi = Random();
        uint8_t ok = 0;
        __asm__("lock cmpxchg16b %[m]\n\tsetz %[ok]" : [m] "+m"(*(__int128*)cell), "+a"(lo), "+d"(hi), [ok] "=r"(ok) : "b"(newLo), "c"(newHi) : "cc");
        Mix(lo);
        Mix(hi);
        Mix(ok);
        Mix(cell[0]);
        Mix(cell[1]);
    }
    Report("Cmpxchg16b");
}

static void Cpuid(void) {
    static const uint32_t leaves[] = {0, 1, 2, 4, 7, 0xd, 0x80000000, 0x80000001, 0x80000002, 0x80000006, 0x80000008, 0x12345, 0x40000000, 0x80000009};
    for (unsigned i = 0; i < sizeof leaves / sizeof leaves[0]; ++i) {
        for (uint32_t sub = 0; sub < 3; ++sub) {
            uint32_t a, b, c, d;
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaves[i]), "c"(sub));
            Mix(a);
            Mix(b);
            Mix(c);
            Mix(d);
        }
    }
    Report("Cpuid");
}

void _start(void* block) {
    (void)block;
    Adcx();
    Adox();
    Shld();
    Shrd();
    Rcl();
    Rcr();
    FlagsTransfer();
    Strings();
    Cmpxchg16b();
    Cpuid();
    exit(0);
}

#ifdef HOST_REFERENCE
int main(void) {
    _start(0);
    return 0;
}
#endif
