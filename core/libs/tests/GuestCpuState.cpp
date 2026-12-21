#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <thread>

#include "prx/libc/include/GuestCpu.hpp"

namespace {

constexpr std::uint32_t Default = 0x1f80;
constexpr std::uint32_t Invalid = 0x01;
constexpr std::uint32_t DivideByZero = 0x04;
constexpr std::uint32_t Overflow = 0x08;
constexpr std::uint32_t Underflow = 0x10;
constexpr std::uint32_t Inexact = 0x20;
constexpr std::uint32_t Flags = 0x3f;
constexpr std::uint32_t RoundingMask = 0x6000;
constexpr std::uint32_t FlushToZero = 0x8000;
constexpr std::uint32_t DenormalsAreZero = 0x0040;

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "guest_cpu_state: %s\n", message);
    std::exit(1);
}

double Divide(double a, double b) {
    volatile double left = a;
    volatile double right = b;
    volatile double result = left / right;
    return result;
}

double Multiply(double a, double b) {
    volatile double left = a;
    volatile double right = b;
    volatile double result = left * right;
    return result;
}

std::uint32_t FlagsAfter(double a, double b, bool multiply) {
    GuestCpu::SetMxcsr(Default);
    if (multiply) Multiply(a, b);
    else Divide(a, b);
    return GuestCpu::Mxcsr() & Flags;
}

void CheckDefault() {
    GuestCpu::SetMxcsr(Default);
    Require(GuestCpu::Mxcsr() == Default, "the default control word does not read back");
    Require((GuestCpu::MxcsrMask() & 0xffbfu) == 0xffbfu, "the control word mask misses a defined bit");
    Require((GuestCpu::Mxcsr() & ~GuestCpu::MxcsrMask()) == 0, "the control word has a bit outside its mask");
}

void CheckRounding() {
    const double third = 1.0 / 3.0;
    const double aboveThird = std::nextafter(third, 1.0);
    const double tenth = 1.0 / 10.0;
    const double belowTenth = std::nextafter(tenth, 0.0);
    const struct {
        std::uint32_t mode;
        double third;
        double negativeThird;
        double tenth;
        double negativeTenth;
    } cases[] = {
        {0x0000, third, -third, tenth, -tenth},
        {0x2000, third, -aboveThird, belowTenth, -tenth},
        {0x4000, aboveThird, -third, tenth, -belowTenth},
        {0x6000, third, -third, belowTenth, -belowTenth},
    };
    for (const auto& entry : cases) {
        GuestCpu::SetMxcsr(Default | entry.mode);
        const double positiveThird = Divide(1.0, 3.0);
        const double negativeThird = Divide(-1.0, 3.0);
        const double positiveTenth = Divide(1.0, 10.0);
        const double negativeTenth = Divide(-1.0, 10.0);
        const auto mode = GuestCpu::Mxcsr() & RoundingMask;
        GuestCpu::SetMxcsr(Default);
        Require(mode == entry.mode, "a rounding mode does not read back");
        Require(positiveThird == entry.third, "1/3 is rounded against the mode set");
        Require(negativeThird == entry.negativeThird, "-1/3 is rounded against the mode set");
        Require(positiveTenth == entry.tenth, "1/10 is rounded against the mode set");
        Require(negativeTenth == entry.negativeTenth, "-1/10 is rounded against the mode set");
    }
}

void CheckFlagsRaised() {
    const double infinity = std::numeric_limits<double>::infinity();
    Require(FlagsAfter(2.0, 4.0, false) == 0, "an exact division raised a flag");
    Require(FlagsAfter(1.0, 0.0, false) == DivideByZero, "1/0 did not raise exactly divide-by-zero");
    Require(FlagsAfter(0.0, 0.0, false) == Invalid, "0/0 did not raise exactly invalid");
    Require(FlagsAfter(infinity, 0.0, true) == Invalid, "infinity times zero did not raise exactly invalid");
    Require(FlagsAfter(1.0, 3.0, false) == Inexact, "1/3 did not raise exactly inexact");
    Require(FlagsAfter(std::numeric_limits<double>::max(), 2.0, true) == (Overflow | Inexact), "an overflow did not raise overflow and inexact");
    Require(FlagsAfter(std::numeric_limits<double>::min(), 3.0, false) == (Underflow | Inexact), "an inexact subnormal result did not raise underflow and inexact");
    GuestCpu::SetMxcsr(Default);
}

void CheckFlagsWritten() {
    for (const std::uint32_t flag : {Invalid, DivideByZero, Overflow, Underflow, Inexact}) {
        GuestCpu::SetMxcsr(Default | flag);
        Require((GuestCpu::Mxcsr() & Flags) == flag, "a written flag does not read back alone");
    }
    GuestCpu::SetMxcsr(Default | Flags);
    Require((GuestCpu::Mxcsr() & Flags) == Flags, "all flags written do not read back");
    Divide(2.0, 4.0);
    Require((GuestCpu::Mxcsr() & Flags) == Flags, "flags are not sticky over an exact operation");
    GuestCpu::SetMxcsr(Default);
    Require((GuestCpu::Mxcsr() & Flags) == 0, "writing the default word did not clear the flags");
}

void CheckFlushToZero() {
    const double smallest = std::numeric_limits<double>::min();
    GuestCpu::SetMxcsr(Default);
    Require(Divide(smallest, 3.0) != 0.0, "a subnormal result is flushed without the flush bits");
    GuestCpu::SetMxcsr(Default | FlushToZero | DenormalsAreZero);
    const double flushed = Divide(smallest, 3.0);
    const auto word = GuestCpu::Mxcsr();
    GuestCpu::SetMxcsr(Default);
    Require(flushed == 0.0, "a subnormal result is kept with the flush bits set");
    Require((word & (FlushToZero | DenormalsAreZero)) == (FlushToZero | DenormalsAreZero), "the flush bits do not read back");
}

void CheckSignalingNan() {
    std::uint32_t bits = 0x7fa00000u;
    float signaling;
    std::memcpy(&signaling, &bits, sizeof(signaling));
    GuestCpu::SetMxcsr(Default);
    GuestCpu::RaiseInvalidForSignalingNan(std::numeric_limits<float>::quiet_NaN());
    Require((GuestCpu::Mxcsr() & Flags) == 0, "a quiet NaN raised a flag");
    GuestCpu::RaiseInvalidForSignalingNan(1.5f);
    Require((GuestCpu::Mxcsr() & Flags) == 0, "a number raised a flag");
    GuestCpu::RaiseInvalidForSignalingNan(signaling);
    Require((GuestCpu::Mxcsr() & Flags) == Invalid, "a signaling NaN did not raise exactly invalid");
    GuestCpu::SetMxcsr(Default);
}

void CheckScale() {
    Require(GuestCpu::X87Scale(1.5, 4) == 24.0, "1.5 scaled by 2^4 is not 24");
    Require(GuestCpu::X87Scale(24.0, -4) == 1.5, "24 scaled by 2^-4 is not 1.5");
    Require(GuestCpu::X87Scale(1.5f, 4) == 24.0f, "1.5f scaled by 2^4 is not 24");
    Require(GuestCpu::X87Scale(-0.0, 7) == 0.0 && std::signbit(GuestCpu::X87Scale(-0.0, 7)), "a scaled negative zero lost its sign");
    Require(std::isinf(GuestCpu::X87Scale(1.0, 2000)), "an overflowing scale is not infinite");
    Require(GuestCpu::X87Scale(1.0, -1074) == std::numeric_limits<double>::denorm_min(), "2^-1074 is not the smallest subnormal");
    Require(GuestCpu::X87Scale(1.0, -1076) == 0.0, "2^-1076 is not zero");
    GuestCpu::SetMxcsr(Default);
}

void CheckX87Words() {
    const auto control = GuestCpu::X87Control();
    Require(control == 0x037f, "the x87 control word does not start at 0x037f");
    GuestCpu::SetX87Control(0x027f);
    Require(GuestCpu::X87Control() == 0x027f, "a written x87 control word does not read back");
    std::uint16_t other = 0;
    std::thread([&] { other = GuestCpu::X87Control(); }).join();
    Require(other == 0x037f, "another thread sees this thread's x87 control word");
    const auto environment = GuestCpu::X87Environment();
    Require((environment[0] & 0xffffu) == 0x027f, "the x87 environment does not carry the control word");
    GuestCpu::SetX87Control(control);
    Require((GuestCpu::X87Environment()[0] & 0xffffu) == 0x037f, "the x87 environment does not follow the control word");
    GuestCpu::SetX87Environment(environment);
    Require(GuestCpu::X87Control() == 0x027f, "a restored x87 environment does not restore the control word");
    GuestCpu::SetX87Control(control);
    GuestCpu::X87ClearExceptions();
    Require((GuestCpu::X87Status() & 0x00ffu) == 0, "cleared x87 exceptions are still set");
}

}

int main() {
    CheckDefault();
    CheckRounding();
    CheckFlagsRaised();
    CheckFlagsWritten();
    CheckFlushToZero();
    CheckSignalingNan();
    CheckScale();
    CheckX87Words();
    std::puts("guest_cpu_state: passed");
    return 0;
}
