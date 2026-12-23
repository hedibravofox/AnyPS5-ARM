#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <setjmp.h>
static sigjmp_buf back;
static void handler(int s) { siglongjmp(back, s); }
int main(void) {
    signal(SIGBUS, handler); signal(SIGSEGV, handler);
    _Alignas(64) static uint8_t buffer[64];
    for (int offset = 0; offset < 16; ++offset) {
        uint64_t* p = (uint64_t*)(buffer + offset);
        uint64_t v = 0; int s;
        if ((s = sigsetjmp(back, 1)) == 0) { __asm__ volatile("ldapr %0, [%1]" : "=r"(v) : "r"(p) : "memory"); printf("ldapr  +%2d ok\n", offset); }
        else printf("ldapr  +%2d signal %d\n", offset, s);
        if ((s = sigsetjmp(back, 1)) == 0) { __asm__ volatile("stlr %0, [%1]" :: "r"(v), "r"(p) : "memory"); printf("stlr   +%2d ok\n", offset); }
        else printf("stlr   +%2d signal %d\n", offset, s);
    }
}
