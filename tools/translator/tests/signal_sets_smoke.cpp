#include "guest_signals.hpp"

extern "C" {

int JumpKeepingCalleeSaved(uint64_t* buffer);
}

asm(".text\n"
    "    .globl JumpKeepingCalleeSaved\nJumpKeepingCalleeSaved:\n"
    "    pushq %rbx\n"
    "    pushq %rbp\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    pushq %rdi\n"
    "    movabsq $0x1111111111111111, %rbx\n"
    "    movabsq $0x2222222222222222, %rbp\n"
    "    movabsq $0x3333333333333333, %r12\n"
    "    movabsq $0x4444444444444444, %r13\n"
    "    movabsq $0x5555555555555555, %r14\n"
    "    movabsq $0x6666666666666666, %r15\n"
    "    movl $1, %esi\n"
    "    call sigsetjmp@PLT\n"
    "    testl %eax, %eax\n"
    "    jnz 1f\n"
    "    xorl %ebx, %ebx\n"
    "    xorl %ebp, %ebp\n"
    "    xorl %r12d, %r12d\n"
    "    xorl %r13d, %r13d\n"
    "    xorl %r14d, %r14d\n"
    "    xorl %r15d, %r15d\n"
    "    movq 0(%rsp), %rdi\n"
    "    movl $42, %esi\n"
    "    call siglongjmp@PLT\n"
    "1:\n"
    "    movabsq $0x1111111111111111, %rcx\n"
    "    cmpq %rcx, %rbx\n"
    "    jne 2f\n"
    "    movabsq $0x2222222222222222, %rcx\n"
    "    cmpq %rcx, %rbp\n"
    "    jne 2f\n"
    "    movabsq $0x3333333333333333, %rcx\n"
    "    cmpq %rcx, %r12\n"
    "    jne 2f\n"
    "    movabsq $0x4444444444444444, %rcx\n"
    "    cmpq %rcx, %r13\n"
    "    jne 2f\n"
    "    movabsq $0x5555555555555555, %rcx\n"
    "    cmpq %rcx, %r14\n"
    "    jne 2f\n"
    "    movabsq $0x6666666666666666, %rcx\n"
    "    cmpq %rcx, %r15\n"
    "    je 3f\n"
    "2:\n"
    "    movl $-1, %eax\n"
    "3:\n"
    "    popq %rdi\n"
    "    popq %r15\n"
    "    popq %r14\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbp\n"
    "    popq %rbx\n"
    "    ret\n");

static bool Equals(const GuestSignalSet& set, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3) {
    return set.bits[0] == w0 && set.bits[1] == w1 && set.bits[2] == w2 && set.bits[3] == w3;
}

static uint32_t BlockedMask() {
    GuestSignalSet current{};
    Require(_sigprocmask(1, nullptr, &current) == 0);
    return current.bits[0];
}

static void SetBlockedMask(uint32_t mask) {
    const GuestSignalSet set{{mask, 0, 0, 0}};
    Require(_sigprocmask(3, &set, nullptr) == 0);
}

static int JumpBack(int saveMask, int value, uint32_t maskAtSet, uint32_t maskAtJump) {
    uint64_t buffer[12]{};
    volatile int jumped = 0;
    SetBlockedMask(maskAtSet);
    const int result = sigsetjmp(buffer, saveMask);
    if (jumped == 0) {
        Require(result == 0);
        jumped = 1;
        SetBlockedMask(maskAtJump);
        siglongjmp(buffer, value);
    }
    return result;
}

static void CheckSiglongjmp() {
    Require(JumpBack(1, 0, 0x5u, 0x30u) == 1);
    Require(BlockedMask() == 0x5u);
    Require(JumpBack(1, 7, 0x9u, 0u) == 7);
    Require(BlockedMask() == 0x9u);
    Require(JumpBack(0, -3, 0x5u, 0x30u) == -3);
    Require(BlockedMask() == 0x30u);
    Require(JumpBack(2, 5, 0x3u, 0x40u) == 5);
    Require(BlockedMask() == 0x3u);
    SetBlockedMask(0);
}

static uint32_t BufferWord(const uint64_t* buffer, size_t offset) {
    uint32_t word = 0;
    memcpy(&word, reinterpret_cast<const unsigned char*>(buffer) + offset, sizeof(word));
    return word;
}

static void CheckSigsetjmp() {
    static constexpr uint32_t Filler = 0xa5a5a5a5u;
    uint64_t buffer[12];
    for (auto& word : buffer) word = 0xa5a5a5a5a5a5a5a5ull;
    SetBlockedMask(0x30u);
    Require(sigsetjmp(buffer, 0) == 0);
    for (size_t offset = 72; offset < 88; offset += 4) Require(BufferWord(buffer, offset) == Filler);
    Require(BufferWord(buffer, 88) == 0);
    Require(BufferWord(buffer, 92) == Filler);
    Require(BlockedMask() == 0x30u);

    SetBlockedMask(0x80000005u);
    Require(sigsetjmp(buffer, 1) == 0);
    Require(BufferWord(buffer, 72) == 0x80000005u);
    for (size_t offset = 76; offset < 88; offset += 4) Require(BufferWord(buffer, offset) == 0);
    Require(BufferWord(buffer, 88) == 1);
    Require(BufferWord(buffer, 92) == Filler);
    Require(BlockedMask() == 0x80000005u);

    SetBlockedMask(0x6u);
    Require(JumpKeepingCalleeSaved(buffer) == 42);
    Require(BlockedMask() == 0x6u);
    SetBlockedMask(0);
}

static int LongjumpBack(int value, uint32_t maskAtSet, uint32_t maskAtJump) {
    uint64_t buffer[12]{};
    volatile int jumped = 0;
    SetBlockedMask(maskAtSet);
    const int result = setjmp(buffer);
    if (jumped == 0) {
        Require(result == 0);
        Require(BufferWord(buffer, 72) == maskAtSet);
        Require(BufferWord(buffer, 88) == 1);
        jumped = 1;
        SetBlockedMask(maskAtJump);
        longjmp(buffer, value);
    }
    return result;
}

static void CheckLongjmp() {
    Require(LongjumpBack(0, 0x5u, 0x30u) == 1);
    Require(BlockedMask() == 0x5u);
    Require(LongjumpBack(7, 0x80000009u, 0u) == 7);
    Require(BlockedMask() == 0x80000009u);
    SetBlockedMask(0);
}

static void CheckInvalidHow() {
    SetBlockedMask(0x5u);
    const GuestSignalSet blocked{{0x30u, 0, 0, 0}};
    static constexpr int howValues[] = {0, 4, -1, 1000};
    for (const int how : howValues) {
        GuestSignalSet previous{{0xa5a5a5a5u, 0xa5a5a5a5u, 0xa5a5a5a5u, 0xa5a5a5a5u}};
        *__error() = 0;
        Require(_sigprocmask(how, &blocked, &previous) == -1 && *__error() == 22);
        Require(Equals(previous, 0xa5a5a5a5u, 0xa5a5a5a5u, 0xa5a5a5a5u, 0xa5a5a5a5u));
        *__error() = 0;
        Require(sigprocmask(how, &blocked, &previous) == -1 && *__error() == 22);
        Require(Equals(previous, 0xa5a5a5a5u, 0xa5a5a5a5u, 0xa5a5a5a5u, 0xa5a5a5a5u));
        Require(BlockedMask() == 0x5u);
        Require(_sigprocmask(how, nullptr, &previous) == 0);
        Require(Equals(previous, 0x5u, 0, 0, 0));
    }
    SetBlockedMask(0);
}

static void CheckBadPointers() {
    constexpr size_t Page = 0x4000;
    void* memory = mmap(nullptr, 3 * Page, 3, 0x1002, -1, 0);
    Require(memory != reinterpret_cast<void*>(static_cast<uintptr_t>(-1)));
    auto* unreadable = reinterpret_cast<GuestSignalSet*>(static_cast<unsigned char*>(memory));
    auto* readOnly = reinterpret_cast<GuestSignalSet*>(static_cast<unsigned char*>(memory) + Page);
    *readOnly = GuestSignalSet{{1u, 2u, 3u, 4u}};
    Require(mprotect(unreadable, Page, 0) == 0);
    Require(mprotect(readOnly, Page, 1) == 0);
    const size_t crossing = Page - 8;
    auto* straddling = reinterpret_cast<GuestSignalSet*>(static_cast<unsigned char*>(memory) + Page + crossing);
    Require(mprotect(static_cast<unsigned char*>(memory) + 2 * Page, Page, 0) == 0);
    GuestSignalSet* bad[] = {nullptr, reinterpret_cast<GuestSignalSet*>(0x10), unreadable};
    for (GuestSignalSet* set : bad) {
        *__error() = 0;
        Require(sigemptyset(set) == -1 && *__error() == 14);
        *__error() = 0;
        Require(sigfillset(set) == -1 && *__error() == 14);
        *__error() = 0;
        Require(sigaddset(set, 1) == -1 && *__error() == 14);
        *__error() = 0;
        Require(sigdelset(set, 1) == -1 && *__error() == 14);
        *__error() = 0;
        Require(sigismember(set, 1) == -1 && *__error() == 14);
        static constexpr int invalidValues[] = {0, -1, 129};
    for (const int invalid : invalidValues) {
            *__error() = 0;
            Require(sigaddset(set, invalid) == -1 && *__error() == 22);
            *__error() = 0;
            Require(sigdelset(set, invalid) == -1 && *__error() == 22);
            *__error() = 0;
            Require(sigismember(set, invalid) == -1 && *__error() == 22);
        }
    }
    *__error() = 0;
    Require(sigismember(readOnly, 1) == 1 && sigismember(readOnly, 2) == 0);
    Require(sigismember(readOnly, 34) == 1 && sigismember(readOnly, 64) == 0);
    Require(*__error() == 0);
    Require(sigemptyset(readOnly) == -1 && *__error() == 14);
    *__error() = 0;
    Require(sigfillset(readOnly) == -1 && *__error() == 14);
    *__error() = 0;
    Require(sigaddset(readOnly, 8) == -1 && *__error() == 14);
    *__error() = 0;
    Require(sigdelset(readOnly, 1) == -1 && *__error() == 14);
    Require(Equals(*readOnly, 1u, 2u, 3u, 4u));
    *__error() = 0;
    Require(sigismember(straddling, 1) == -1 && *__error() == 14);
    *__error() = 0;
    Require(sigaddset(straddling, 1) == -1 && *__error() == 14);
    Require(mprotect(memory, 3 * Page, 3) == 0);
    Require(Equals(*readOnly, 1u, 2u, 3u, 4u));
    Require(munmap(memory, 3 * Page) == 0);
    *__error() = 0;
}

extern "C" [[noreturn]] void _start(void*) {
    CheckBadPointers();
    CheckSigsetjmp();
    CheckSiglongjmp();
    CheckLongjmp();
    CheckInvalidHow();
    static constexpr int Untouched = 5;
    GuestSignalSet set{{0x12345678u, 0x9abcdef0u, 0xffffffffu, 1u}};
    *__error() = Untouched;
    Require(sigemptyset(&set) == 0);
    Require(Equals(set, 0, 0, 0, 0));
    Require(*__error() == Untouched);

    Require(sigfillset(&set) == 0);
    Require(Equals(set, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu));
    for (int signal = 1; signal <= 128; ++signal) Require(sigismember(&set, signal) == 1);
    Require(*__error() == Untouched);

    Require(sigemptyset(&set) == 0);
    Require(sigaddset(&set, 1) == 0);
    Require(Equals(set, 1u, 0, 0, 0));
    Require(sigaddset(&set, 32) == 0);
    Require(Equals(set, 0x80000001u, 0, 0, 0));
    Require(sigaddset(&set, 33) == 0);
    Require(Equals(set, 0x80000001u, 1u, 0, 0));
    Require(sigaddset(&set, 65) == 0);
    Require(Equals(set, 0x80000001u, 1u, 1u, 0));
    Require(sigaddset(&set, 96) == 0);
    Require(Equals(set, 0x80000001u, 1u, 0x80000001u, 0));
    Require(sigaddset(&set, 128) == 0);
    Require(Equals(set, 0x80000001u, 1u, 0x80000001u, 0x80000000u));
    Require(sigaddset(&set, 33) == 0);
    Require(Equals(set, 0x80000001u, 1u, 0x80000001u, 0x80000000u));
    Require(*__error() == Untouched);

    Require(sigismember(&set, 1) == 1);
    Require(sigismember(&set, 2) == 0);
    Require(sigismember(&set, 32) == 1);
    Require(sigismember(&set, 33) == 1);
    Require(sigismember(&set, 64) == 0);
    Require(sigismember(&set, 65) == 1);
    Require(sigismember(&set, 96) == 1);
    Require(sigismember(&set, 97) == 0);
    Require(sigismember(&set, 128) == 1);
    Require(*__error() == Untouched);

    Require(sigdelset(&set, 1) == 0);
    Require(Equals(set, 0x80000000u, 1u, 0x80000001u, 0x80000000u));
    Require(sigdelset(&set, 32) == 0);
    Require(Equals(set, 0, 1u, 0x80000001u, 0x80000000u));
    Require(sigdelset(&set, 33) == 0);
    Require(Equals(set, 0, 0, 0x80000001u, 0x80000000u));
    Require(sigdelset(&set, 96) == 0);
    Require(Equals(set, 0, 0, 1u, 0x80000000u));
    Require(sigdelset(&set, 128) == 0);
    Require(Equals(set, 0, 0, 1u, 0));
    Require(sigdelset(&set, 2) == 0);
    Require(Equals(set, 0, 0, 1u, 0));
    Require(sigismember(&set, 128) == 0);
    Require(*__error() == Untouched);

    static constexpr int invalidValues[] = {0, -1, 129, 1000, -2147483647 - 1, 2147483647};
    for (const int invalid : invalidValues) {
        *__error() = 0;
        Require(sigaddset(&set, invalid) == -1 && *__error() == 22);
        *__error() = 0;
        Require(sigdelset(&set, invalid) == -1 && *__error() == 22);
        *__error() = 0;
        Require(sigismember(&set, invalid) == -1 && *__error() == 22);
        Require(Equals(set, 0, 0, 1u, 0));
    }

    Require(sigfillset(&set) == 0);
    for (const int invalid : invalidValues) {
        Require(sigaddset(&set, invalid) == -1 && *__error() == 22);
        Require(sigdelset(&set, invalid) == -1 && *__error() == 22);
        Require(sigismember(&set, invalid) == -1 && *__error() == 22);
        Require(Equals(set, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu));
    }

    const GuestSignalSet empty{{0, 0, 0, 0}};
    Require(sigismember(&empty, 1) == 0);
    Require(sigismember(&empty, 128) == 0);
    exit(0);
}
