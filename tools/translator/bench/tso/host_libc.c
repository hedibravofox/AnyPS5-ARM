#include <stdio.h>
#include <stdlib.h>
#include <time.h>

unsigned long long BenchNow(void) __asm__("_qpAAfVNqJto");
void BenchReport(const char* name, unsigned long long nanoseconds) __asm__("_gOh0D1Q0Rrg");
void GuestExit(int code) __asm__("_uMei1W9uyNo");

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
