#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "SceTypes.hpp"
#include "prx/libc/include/HostArguments.hpp"

namespace {

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "host_arguments: %s\n", message);
    std::exit(1);
}

struct Read {
    int first;
    double second;
    const char* third;
    long long fourth;
    unsigned int fifth;
    double sixth;
    int seventh;
    void* eighth;
    unsigned long long ninth;
    double tenth;
    int eleventh;
    double doubles[7];
    long long last;
};

[[gnu::noinline]] Read Mixed(const char* format, ...) {
    Read read{};
    APS5_VA_BEGIN(format);
    read.first = APS5_VA_ARG(int);
    read.second = APS5_VA_ARG(double);
    read.third = APS5_VA_ARG(const char*);
    read.fourth = APS5_VA_ARG(long long);
    read.fifth = APS5_VA_ARG(unsigned int);
    read.sixth = APS5_VA_ARG(double);
    read.seventh = APS5_VA_ARG(int);
    read.eighth = APS5_VA_ARG(void*);
    read.ninth = APS5_VA_ARG(unsigned long long);
    read.tenth = APS5_VA_ARG(double);
    read.eleventh = APS5_VA_ARG(int);
    for (double& value : read.doubles) value = APS5_VA_ARG(double);
    read.last = APS5_VA_ARG(long long);
    APS5_VA_END();
    return read;
}

[[gnu::noinline]] long long Sum(int count, ...) {
    long long total = 0;
    APS5_VA_BEGIN(count);
    for (int index = 0; index < count; ++index) total += APS5_VA_ARG(int);
    APS5_VA_END();
    return total;
}

void CheckMixed() {
    static int target;
    const char* const text = "text";
    const Read read = Mixed("", -7, 1.5, text, -0x123456789abcdefLL, 0xfedcba98u, -2.25, 'c', static_cast<void*>(&target), 0xffffffffffffffffULL, 3.75f,
                            static_cast<short>(-3), 4.5, 5.5, 6.5, 7.5, 8.5, 9.5, 10.5, 0x7fffffffffffffffLL);
    Require(read.first == -7, "the first int is wrong");
    Require(read.second == 1.5, "the first double is wrong");
    Require(read.third == text, "the pointer to text is wrong");
    Require(read.fourth == -0x123456789abcdefLL, "the long long is wrong");
    Require(read.fifth == 0xfedcba98u, "the unsigned int is wrong");
    Require(read.sixth == -2.25, "the second double is wrong");
    Require(read.seventh == 'c', "the promoted char is wrong");
    Require(read.eighth == &target, "the void pointer is wrong");
    Require(read.ninth == 0xffffffffffffffffULL, "the unsigned long long is wrong");
    Require(read.tenth == 3.75, "the promoted float is wrong");
    Require(read.eleventh == -3, "the promoted short is wrong");
    for (int index = 0; index < 7; ++index) Require(read.doubles[index] == 4.5 + index, "a double past the eighth floating-point argument is wrong");
    Require(read.last == 0x7fffffffffffffffLL, "the last long long is wrong");
}

void CheckCounts() {
    Require(Sum(0) == 0, "no argument does not sum to zero");
    Require(Sum(1, 5) == 5, "one argument is wrong");
    Require(Sum(12, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, -12) == 54, "twelve int arguments are wrong");
}

#if defined(__aarch64__)
constexpr std::uint64_t GuestCallMark = 0x4150533556415247ull;

struct GuestCall {
    alignas(16) unsigned char registers[176];
    std::uint64_t overflow[3];
};

GuestCall* runningGuestCall = nullptr;

}

extern "C" int aps5_guest_va_list(const void* hostArguments, VaList* list, void* saveArea) {
    std::uint64_t marked[2];
    std::memcpy(marked, hostArguments, sizeof(marked));
    if (runningGuestCall == nullptr || marked[0] != GuestCallMark || marked[1] != reinterpret_cast<std::uint64_t>(runningGuestCall)) return -1;
    std::memcpy(saveArea, runningGuestCall->registers, sizeof(runningGuestCall->registers));
    list->gp_offset = 8;
    list->fp_offset = 48;
    list->overflow_arg_area = runningGuestCall->overflow;
    list->reg_save_area = saveArea;
    return 0;
}

namespace {

[[gnu::noinline]] double ReadGuest(const char* kinds, ...) {
    double total = 0;
    APS5_VA_BEGIN(kinds);
    for (const char* kind = kinds; *kind != 0; ++kind) total = total * 3 + (*kind == 'd' ? APS5_VA_ARG(double) : static_cast<double>(APS5_VA_ARG(long long)));
    APS5_VA_END();
    return total;
}

[[gnu::noinline]] bool ReadsHostPair(long long first, long long second, ...) {
    APS5_VA_BEGIN(second);
    const long long readFirst = APS5_VA_ARG(long long);
    const long long readSecond = APS5_VA_ARG(long long);
    APS5_VA_END();
    return readFirst == first && readSecond == second;
}

void CheckGuest() {
    GuestCall call{};
    const long long integers[] = {10, 20, 30, 40, 50};
    for (int index = 0; index < 5; ++index) std::memcpy(call.registers + 8 + index * 8, &integers[index], 8);
    for (int index = 0; index < 8; ++index) {
        const double value = 0.5 + index;
        std::memcpy(call.registers + 48 + index * 16, &value, 8);
    }
    const long long sixty = 60, seventy = 70;
    const double overflowDouble = 8.5;
    std::memcpy(&call.overflow[0], &sixty, 8);
    std::memcpy(&call.overflow[1], &overflowDouble, 8);
    std::memcpy(&call.overflow[2], &seventy, 8);
    const char* const kinds = "ididdiddidddiidi";
    const double values[] = {10, 0.5, 20, 1.5, 2.5, 30, 3.5, 4.5, 40, 5.5, 6.5, 7.5, 50, 60, 8.5, 70};
    double expected = 0;
    for (const double value : values) expected = expected * 3 + value;
    runningGuestCall = &call;
    const double read = ReadGuest(kinds, GuestCallMark, &call);
    const long long callAddress = reinterpret_cast<long long>(&call);
    const bool hostWithoutMark = ReadsHostPair(GuestCallMark + 1, callAddress, GuestCallMark + 1, callAddress);
    const bool hostWithOtherCall = ReadsHostPair(GuestCallMark, callAddress + 8, GuestCallMark, callAddress + 8);
    runningGuestCall = nullptr;
    Require(read == expected, "a guest call's integer, double and overflow arguments are not read in order");
    Require(hostWithoutMark, "host arguments without the guest call mark are read as a guest list");
    Require(hostWithOtherCall, "host arguments that name another guest call are read as a guest list");
}

[[gnu::noinline]] VaList Capture(const char* format, ...) {
    APS5_VA_BEGIN(format);
    const VaList list = args[0];
    APS5_VA_END();
    return list;
}

void CheckMark() {
    const VaList host = Capture("", 1);
    Require(LibcDetail::IsHostArgumentList(host), "a list built over host arguments is not marked");
    Require(host.gp_offset >= 48 && host.fp_offset >= 176, "a host list does not read as one whose register areas are used up");
    VaList guest{};
    guest.gp_offset = 48;
    guest.fp_offset = 176;
    Require(!LibcDetail::IsHostArgumentList(guest), "a guest list whose register areas are used up reads as a host list");
    guest.gp_offset = 0;
    guest.fp_offset = 48;
    Require(!LibcDetail::IsHostArgumentList(guest), "a fresh guest list reads as a host list");
}
#endif

}

int main() {
    CheckMixed();
    CheckCounts();
#if defined(__aarch64__)
    CheckMark();
    CheckGuest();
#endif
    std::puts("host_arguments: passed");
    return 0;
}
