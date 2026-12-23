typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;

void* mmap(void* address, u64 length, int protection, int flags, int descriptor, long offset);
int mprotect(void* address, u64 length, int protection);
void exit(int code);

static int failure;

static void Require(int condition, int code) {
    if (!condition && failure == 0) failure = code;
}

static u64 seed = 0x9e3779b97f4a7c15ul;

static u64 Random(void) {
    static const u64 edges[6] = {0, ~0ul, 0x8000800080008000ul, 0x7fff7fff7fff7ffful, 0x8080808080808080ul, 0x7f7f7f7f7f7f7f7ful};
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed % 7 == 0 ? edges[(seed >> 8) % 6] : seed;
}

static u8 Byte(u64 value, int lane) { return (u8)(value >> (lane * 8)); }
static u16 Word(u64 value, int lane) { return (u16)(value >> (lane * 16)); }
static u32 Double(u64 value, int lane) { return (u32)(value >> (lane * 32)); }
static u64 PutByte(u8 value, int lane) { return (u64)value << (lane * 8); }
static u64 PutWord(u16 value, int lane) { return (u64)value << (lane * 16); }
static u64 PutDouble(u32 value, int lane) { return (u64)value << (lane * 32); }
static int Clamp(int value, int low, int high) { return value < low ? low : value > high ? high : value; }

#define BINARY(name, a, b) ({ u64 result_; __asm__ volatile("movq %1, %%mm3\n\t" name " %2, %%mm3\n\tmovq %%mm3, %0" : "=r"(result_) : "r"(a), "m"(b) : "mm3"); result_; })
#define REGISTERS(name, a, b) ({ u64 result_; __asm__ volatile("movq %1, %%mm0\n\tmovq %2, %%mm7\n\t" name " %%mm7, %%mm0\n\tmovq %%mm0, %0" : "=r"(result_) : "m"(a), "r"(b) : "mm0", "mm7"); result_; })
#define SHIFT(name, a, count) ({ u64 result_; __asm__ volatile("movq %1, %%mm5\n\t" name " %2, %%mm5\n\tmovq %%mm5, %0" : "=r"(result_) : "r"(a), "i"(count) : "mm5"); result_; })
#define LANES(count, expression) ({ u64 sum_ = 0; for (int i = 0; i < (count); ++i) sum_ |= (expression); sum_; })
#define CHECK(name, expected, code) Require(BINARY(name, a, b) == (expected) && REGISTERS(name, a, b) == (expected), code)

static void Arithmetic(void) {
    for (int round = 0; round < 2000; ++round) {
        const u64 a = Random(), b = Random();
        CHECK("paddb", LANES(8, PutByte((u8)(Byte(a, i) + Byte(b, i)), i)), 10);
        CHECK("paddq", a + b, 11);
        CHECK("psubd", LANES(2, PutDouble(Double(a, i) - Double(b, i), i)), 12);
        CHECK("paddusb", LANES(8, PutByte((u8)Clamp(Byte(a, i) + Byte(b, i), 0, 255), i)), 13);
        CHECK("psubsw", LANES(4, PutWord((u16)Clamp((short)Word(a, i) - (short)Word(b, i), -32768, 32767), i)), 14);
        CHECK("pmullw", LANES(4, PutWord((u16)((short)Word(a, i) * (short)Word(b, i)), i)), 15);
        CHECK("pmulhw", LANES(4, PutWord((u16)(((short)Word(a, i) * (short)Word(b, i)) >> 16), i)), 16);
        CHECK("pmaddwd", LANES(2, PutDouble((u32)((short)Word(a, 2 * i) * (short)Word(b, 2 * i)) + (u32)((short)Word(a, 2 * i + 1) * (short)Word(b, 2 * i + 1)), i)), 17);
        CHECK("pavgb", LANES(8, PutByte((u8)((Byte(a, i) + Byte(b, i) + 1) >> 1), i)), 18);
        CHECK("pcmpgtw", LANES(4, PutWord((short)Word(a, i) > (short)Word(b, i) ? 0xffff : 0, i)), 19);
        CHECK("pandn", ~a & b, 20);
        CHECK("pxor", a ^ b, 21);
        u64 distance = 0;
        for (int i = 0; i < 8; ++i) distance += (u64)(Byte(a, i) > Byte(b, i) ? Byte(a, i) - Byte(b, i) : Byte(b, i) - Byte(a, i));
        CHECK("psadbw", distance, 22);
        CHECK("packsswb", LANES(8, PutByte((u8)Clamp((short)Word(i < 4 ? a : b, i & 3), -128, 127), i)), 23);
        CHECK("packuswb", LANES(8, PutByte((u8)Clamp((short)Word(i < 4 ? a : b, i & 3), 0, 255), i)), 24);
        CHECK("packssdw", LANES(4, PutWord((u16)Clamp((int)Double(i < 2 ? a : b, i & 1), -32768, 32767), i)), 25);
        CHECK("punpckhbw", LANES(8, PutByte(Byte(i & 1 ? b : a, 4 + i / 2), i)), 26);
        CHECK("punpckhwd", LANES(4, PutWord(Word(i & 1 ? b : a, 2 + i / 2), i)), 27);
        CHECK("punpcklbw", LANES(8, PutByte(Byte(i & 1 ? b : a, i / 2), i)), 28);
        CHECK("punpckldq", LANES(2, PutDouble(Double(i & 1 ? b : a, 0), i)), 29);
        CHECK("pshufb", LANES(8, PutByte(Byte(b, i) & 0x80 ? 0 : Byte(a, Byte(b, i) & 7), i)), 30);
        CHECK("phaddw", LANES(4, PutWord((u16)(Word(i < 2 ? a : b, 2 * (i & 1)) + Word(i < 2 ? a : b, 2 * (i & 1) + 1)), i)), 31);
        CHECK("pshufw $0x1b,", LANES(4, PutWord(Word(b, 3 - i), i)), 32);
        CHECK("palignr $3,", a << 40 | b >> 24, 33);
        CHECK("palignr $11,", a >> 24, 34);
        CHECK("palignr $16,", 0ul, 35);
        const u64 count = b & 0x1f;
        Require(REGISTERS("psllw", a, count) == (count > 15 ? 0 : LANES(4, PutWord((u16)(Word(a, i) << count), i))), 36);
        Require(REGISTERS("psraw", a, count) == LANES(4, PutWord((u16)((short)Word(a, i) >> (count > 15 ? 15 : count)), i)), 37);
        Require(REGISTERS("psrlq", a, b) == (b > 63 ? 0 : a >> b), 38);
        Require(SHIFT("psrld", a, 5) == LANES(2, PutDouble(Double(a, i) >> 5, i)), 39);
        Require(SHIFT("psllq", a, 64) == 0, 40);
        u32 mask = 0, expected = 0;
        __asm__ volatile("movq %1, %%mm1\n\tpmovmskb %%mm1, %0" : "=r"(mask) : "r"(a) : "mm1");
        for (int i = 0; i < 8; ++i) expected |= (u32)(Byte(a, i) >> 7) << i;
        Require(mask == expected, 41);
        __asm__ volatile("movq %1, %%mm1\n\tpextrw $2, %%mm1, %0" : "=r"(mask) : "r"(a) : "mm1");
        Require(mask == Word(a, 2), 42);
        u64 inserted = 0;
        __asm__ volatile("movq %1, %%mm1\n\tpinsrw $6, %2, %%mm1\n\tmovq %%mm1, %0" : "=r"(inserted) : "r"(a), "r"((u32)b) : "mm1");
        Require(inserted == ((a & ~(0xfffful << 32)) | PutWord((u16)b, 2)), 43);
    }
    __asm__ volatile("emms");
}

static void Memory(void) {
    u8* pages = mmap(0, 0x8000, 3, 0x1002, -1, 0);
    Require(pages != (u8*)-1 && mprotect(pages + 0x4000, 0x4000, 0) == 0, 50);
    if (failure != 0) return;
    u32* last = (u32*)(pages + 0x4000 - 4);
    *last = 0x44332211;
    u64 result = 0;
    __asm__ volatile("movq %1, %%mm0\n\tpunpcklbw %2, %%mm0\n\tmovq %%mm0, %0" : "=r"(result) : "r"(0x8877665504030201ul), "m"(*last) : "mm0");
    Require(result == 0x4404330322021101ul, 51);
    __asm__ volatile("movd %1, %%mm0\n\tmovq %%mm0, %0" : "=r"(result) : "m"(*last) : "mm0");
    Require(result == 0x44332211ul, 52);
    __asm__ volatile("movq %0, %%mm0\n\tmovd %%mm0, %1" : : "r"(0x99999999aabbccddul), "m"(*last) : "mm0", "memory");
    Require(*last == 0xaabbccddu, 53);
    u64 target = 0x1111111111111111ul;
    __asm__ volatile("movq %0, %%mm2\n\tmovq %1, %%mm4\n\tmaskmovq %%mm4, %%mm2" : : "r"(0x8877665544332211ul), "r"(0x80007fff00800001ul), "D"(&target) : "mm2", "mm4", "memory");
    Require(target == 0x8811115511331111ul, 54);
    u64 wide[2] = {0x1111111111111111ul, 0x2222222222222222ul};
    const u64 value[2] = {0x8877665544332211ul, 0xffeeddccbbaa9988ul};
    const u64 mask[2] = {0x80ul, 0x80000000000000fful};
    __asm__ volatile("movdqu %0, %%xmm2\n\tmovdqu %1, %%xmm4\n\tmaskmovdqu %%xmm4, %%xmm2" : : "m"(value), "m"(mask), "D"(wide) : "xmm2", "xmm4", "memory");
    Require(wide[0] == 0x1111111111111111ul && wide[1] == 0xff22222222222288ul, 55);
    __asm__ volatile("movq %1, %%mm6\n\tmovntq %%mm6, %0\n\tsfence" : "=m"(target) : "r"(0x123456789abcdef0ul) : "mm6");
    Require(target == 0x123456789abcdef0ul, 56);
    __asm__ volatile("emms");
}

static void Conversions(void) {
    const float singles[4] = {2.5f, -3.5f, 7.0f, 8.0f};
    const double doubles[2] = {1e10, -1.75};
    const u64 integers = (u64)(u32)-7 << 32 | 9u;
    float converted[4];
    double wide[2];
    u64 result = 0;
    __asm__ volatile("movups %1, %%xmm1\n\tcvtps2pi %%xmm1, %%mm1\n\tmovq %%mm1, %0" : "=r"(result) : "m"(singles) : "xmm1", "mm1");
    Require(result == ((u64)(u32)-4 << 32 | 2u), 60);
    __asm__ volatile("cvttps2pi %1, %%mm1\n\tmovq %%mm1, %0" : "=r"(result) : "m"(singles) : "mm1");
    Require(result == ((u64)(u32)-3 << 32 | 2u), 61);
    __asm__ volatile("movupd %1, %%xmm1\n\tcvtpd2pi %%xmm1, %%mm1\n\tmovq %%mm1, %0" : "=r"(result) : "m"(doubles) : "xmm1", "mm1");
    Require(result == ((u64)(u32)-2 << 32 | 0x80000000u), 62);
    __asm__ volatile("movups %1, %%xmm1\n\tcvtpi2ps %2, %%xmm1\n\tmovups %%xmm1, %0" : "=m"(converted) : "m"(singles), "m"(integers) : "xmm1");
    Require(converted[0] == 9.0f && converted[1] == -7.0f && converted[2] == 7.0f && converted[3] == 8.0f, 63);
    __asm__ volatile("movq %1, %%mm1\n\tcvtpi2pd %%mm1, %%xmm1\n\tmovupd %%xmm1, %0" : "=m"(wide) : "r"(integers) : "xmm1", "mm1");
    Require(wide[0] == 9.0 && wide[1] == -7.0, 64);
    u64 moved[2];
    __asm__ volatile("movups %1, %%xmm1\n\tmovdq2q %%xmm1, %%mm1\n\tmovq2dq %%mm1, %%xmm1\n\tmovups %%xmm1, %0" : "=m"(moved) : "m"(singles) : "xmm1", "mm1");
    Require(moved[0] == (0xc0600000ul << 32 | 0x40200000ul) && moved[1] == 0, 65);
    __asm__ volatile("emms");
}

typedef struct {
    _Alignas(16) u8 bytes[512];
} Image;

static u64 Mantissa(const Image* image, int index) { return *(const u64*)(image->bytes + 32 + 16 * index); }
static u16 Exponent(const Image* image, int index) { return *(const u16*)(image->bytes + 40 + 16 * index); }
static int Top(const Image* image) { return *(const u16*)(image->bytes + 2) >> 11 & 7; }

static void SharedState(void) {
    static const u64 values[4] = {0x0123456789abcdeful, 0x8000000000000000ul, 0xc000000000000000ul, 0};
    Image image, restored;
    u64 result = 0;
    __asm__ volatile("fninit\n\tfld1\n\tmovq %%mm7, %0\n\tfxsave %1" : "=r"(result), "=m"(image) : : "mm7");
    Require(result == 0x8000000000000000ul, 70);
    Require(Top(&image) == 0 && Mantissa(&image, 7) == 0x8000000000000000ul && Exponent(&image, 7) == 0x3fff, 71);
    for (int i = 0; i < 4; ++i) {
        __asm__ volatile("movq %1, %%mm2\n\tfxsave %0" : "=m"(image) : "r"(values[i]) : "mm2");
        Require(Mantissa(&image, 2) == values[i] && Exponent(&image, 2) == 0xffff, 72);
        __asm__ volatile("pxor %%mm2, %%mm2\n\tfxrstor %1\n\tmovq %%mm2, %0" : "=r"(result) : "m"(image) : "mm2");
        Require(result == values[i], 73);
    }
    double number = 0;
    __asm__ volatile("movq %1, %%mm7\n\temms\n\tfldl %2\n\tfxsave %0\n\tfstpl %3" : "=m"(image) : "r"(~0ul), "m"((double){-0.75}), "m"(number) : "mm7", "memory");
    Require(number == -0.75, 74);
    Require(Top(&image) == 7 && Mantissa(&image, 0) == 0xc000000000000000ul && Exponent(&image, 0) == 0xbffe, 75);
    __asm__ volatile("fldl %1\n\tfxsave %0\n\tfstp %%st(0)\n\tfxrstor %0\n\tfstpl %2" : "+m"(image) : "m"((double){-__builtin_inf()}), "m"(number) : "memory");
    Require(number == -__builtin_inf(), 76);
    __asm__ volatile("movq %1, %%mm1\n\tmovq %2, %%mm6\n\tfxsave %0\n\temms\n\tfxrstor %0\n\tfxsave %3" : "+m"(image) : "r"(values[0]), "r"(~values[0]), "m"(restored) : "mm1", "mm6", "memory");
    Require(Mantissa(&restored, 1) == values[0] && Mantissa(&restored, 6) == ~values[0], 77);
    __asm__ volatile("emms");
}

static u64 Sum(const u64* values, u64 count) {
    u64 result = 0;
    __asm__ volatile("pxor %%mm0, %%mm0\n1:\n\tpaddw (%1), %%mm0\n\tadd $8, %1\n\tdec %2\n\tjnz 1b\n\tmovq %%mm0, %0\n\temms" : "=r"(result), "+r"(values), "+r"(count) : : "mm0", "memory", "cc");
    return result;
}

static void Loop(void) {
    static u64 values[4096];
    u64 expected = 0;
    for (int i = 0; i < 4096; ++i) values[i] = Random();
    for (int k = 0; k < 4096; ++k) expected = LANES(4, PutWord((u16)(Word(expected, i) + Word(values[k], i)), i));
    Require(Sum(values, 4096) == expected, 80);
}

void _start(void) {
    Arithmetic();
    Memory();
    Conversions();
    SharedState();
    Loop();
    exit(failure);
}
