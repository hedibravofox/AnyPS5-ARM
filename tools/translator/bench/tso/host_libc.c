#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#ifdef HOST_REFERENCE
#define GUEST_NAME(nid)
#else
#define GUEST_NAME(nid) __asm__("_" nid)
#endif

unsigned long long BenchNow(void) GUEST_NAME("qpAAfVNqJto");
void BenchReport(const char* name, unsigned long long nanoseconds) GUEST_NAME("gOh0D1Q0Rrg");
void GuestExit(int code) GUEST_NAME("uMei1W9uyNo");
void BenchCheck(const char* name, unsigned long long value) GUEST_NAME("lumpNlrI8xs");

void BenchCheck(const char* name, unsigned long long value) {
    fprintf(stderr, "check %s %016llx\n", name, value);
}

unsigned long long BenchNow(void) {
    return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
}

void BenchReport(const char* name, unsigned long long nanoseconds) {
    printf("%s %.3f\n", name, nanoseconds * 1e-6);
    fflush(stdout);
}

void GuestExit(int code) {
    exit(code);
}
