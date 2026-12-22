#include "prx/libc/include/GuestCpu.hpp"
#include "prx/libc/include/X87Math.hpp"
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

template<typename T>
T Opaque(T value) {
    asm volatile("" : "+m"(value));
    return value;
}

struct Bits {
    std::uint16_t signExponent;
    std::uint64_t mantissa;
};

Bits Read(const X87LongDouble value) {
    unsigned char bytes[sizeof(X87LongDouble)];
    std::memcpy(bytes, &value, sizeof(bytes));
    Bits bits{};
    std::memcpy(&bits.mantissa, bytes, sizeof(bits.mantissa));
    std::memcpy(&bits.signExponent, bytes + 8, sizeof(bits.signExponent));
    return bits;
}

void Expect(const char* name, const X87LongDouble value, const std::uint16_t signExponent, const std::uint64_t mantissa) {
    const Bits bits = Read(value);
    if (bits.signExponent == signExponent && bits.mantissa == mantissa) return;
    std::fprintf(stderr, "%s: %04x %016llx, expected %04x %016llx\n", name, bits.signExponent, static_cast<unsigned long long>(bits.mantissa), signExponent,
                 static_cast<unsigned long long>(mantissa));
    std::abort();
}

void Require(const bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "%s\n", message);
    std::abort();
}

X87LongDouble Third() { return Opaque(X87LongDouble(1)) / Opaque(X87LongDouble(3)); }

void CheckArithmetic() {
    GuestCpu::SetX87Control(0x037f);
    Expect("1/3", Third(), 0x3ffd, 0xaaaaaaaaaaaaaaabull);
    GuestCpu::SetX87Control(0x027f);
    Expect("1/3 at double precision", Third(), 0x3ffd, 0xaaaaaaaaaaaaa800ull);
    GuestCpu::SetX87Control(0x007f);
    Expect("1/3 at single precision", Third(), 0x3ffd, 0xaaaaab0000000000ull);
    GuestCpu::SetX87Control(0x077f);
    Expect("1/3 rounded down", Third(), 0x3ffd, 0xaaaaaaaaaaaaaaaaull);
    GuestCpu::SetX87Control(0x037f);
    Expect("sqrt 2", X87Math::sqrt(Opaque(X87LongDouble(2))), 0x3fff, 0xb504f333f9de6484ull);
    Expect("decimal literal", 0.1_x87, 0x3ffb, 0xcccccccccccccccdull);
    Expect("hexadecimal literal", 0xb.17217f7d1cf79acp-4_x87, 0x3ffe, 0xb17217f7d1cf79acull);
    Require(static_cast<double>(Third()) == 0x1.5555555555555p-2, "1/3 narrows to double");
    Require(static_cast<int>(Opaque(X87LongDouble(-7.75))) == -7, "conversion to int truncates");
}

void CheckFlags() {
    GuestCpu::SetX87Control(0x037f);
    GuestCpu::X87ClearExceptions();
    Expect("1/0", Opaque(X87LongDouble(1)) / Opaque(X87LongDouble(0)), 0x7fff, 0x8000000000000000ull);
    Require((GuestCpu::X87Status() & 0x3f) == 0x04, "1/0 raises divide by zero");
    GuestCpu::X87ClearExceptions();
    Expect("0/0", Opaque(X87LongDouble(0)) / Opaque(X87LongDouble(0)), 0xffff, 0xc000000000000000ull);
    Require((GuestCpu::X87Status() & 0x3f) == 0x01, "0/0 raises invalid");
    GuestCpu::X87ClearExceptions();
    Opaque(Third());
    Require((GuestCpu::X87Status() & 0x3f) == 0x20, "1/3 raises inexact");
    GuestCpu::X87ClearExceptions();
}

void CheckExact() {
    const X87LongDouble justAbove = Opaque(1 + 0x1p-63_x87);
    const X87LongDouble justBelow = Opaque(1 - 0x1p-63_x87);
    Expect("fma keeps the low product", X87Math::fma(justAbove, justBelow, Opaque(X87LongDouble(-1))), 0xbf81, 0x8000000000000000ull);
    Expect("fma of 1/3", X87Math::fma(Third(), Opaque(X87LongDouble(3)), Opaque(X87LongDouble(-1))), 0x3fbe, 0x8000000000000000ull);
    Expect("fmod", X87Math::fmod(Opaque(X87LongDouble(10.5)), Opaque(X87LongDouble(3))), 0x3fff, 0xc000000000000000ull);
    Expect("remainder", X87Math::remainder(Opaque(X87LongDouble(10.5)), Opaque(X87LongDouble(3))), 0xbfff, 0xc000000000000000ull);
    int quotient = 0;
    X87Math::remquo(Opaque(X87LongDouble(10.5)), Opaque(X87LongDouble(3)), &quotient);
    Require((quotient & 7) == 4, "remquo keeps the low quotient bits");
    Expect("scalbn to the smallest subnormal", X87Math::scalbn(Opaque(X87LongDouble(1)), -16445), 0x0000, 0x0000000000000001ull);
    Expect("scalbn ties to zero", X87Math::scalbn(Opaque(X87LongDouble(1)), -16446), 0x0000, 0x0000000000000000ull);
    int exponent = 0;
    Expect("frexp", X87Math::frexp(Opaque(X87LongDouble(48)), &exponent), 0x3ffe, 0xc000000000000000ull);
    Require(exponent == 6, "frexp returns the exponent");
    Require(X87Math::llrint(Opaque(X87LongDouble(2.5))) == 2, "llrint rounds to even");
    GuestCpu::SetX87Control(0x0b7f);
    Require(X87Math::llrint(Opaque(X87LongDouble(2.5))) == 3, "llrint follows the rounding control");
    GuestCpu::SetX87Control(0x037f);
}

void CheckParsing() {
    char* end = nullptr;
    Expect("strtold 0.1", X87Math::strtold(" 0.1x", &end), 0x3ffb, 0xcccccccccccccccdull);
    Require(*end == 'x', "strtold stops after the number");
    Expect("strtold hexadecimal", X87Math::strtold("0x1.8p1", nullptr), 0x4000, 0xc000000000000000ull);
    errno = 0;
    Expect("strtold overflow", X87Math::strtold("1e5000", nullptr), 0x7fff, 0x8000000000000000ull);
    Require(errno == ERANGE, "strtold overflow sets ERANGE");
    Expect("strtold negative infinity", X87Math::strtold("-Infinity", nullptr), 0xffff, 0x8000000000000000ull);
}

}

int main() {
    CheckArithmetic();
    CheckFlags();
    CheckExact();
    CheckParsing();
    return 0;
}
