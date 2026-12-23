#include "guest_signals.hpp"

extern "C" {

int UnderscoreJumpKeepingCalleeSaved(uint64_t* buffer);
}

asm(".text\n"
    "    .globl UnderscoreJumpKeepingCalleeSaved\nUnderscoreJumpKeepingCalleeSaved:\n"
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
    "    call _setjmp@PLT\n"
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
    "    call _longjmp@PLT\n"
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

static constexpr uint32_t Filler = 0xa5a5a5a5u;

static uint32_t BlockedMask() {
    GuestSignalSet current{};
    Require(_sigprocmask(1, nullptr, &current) == 0);
    return current.bits[0];
}

static void SetBlockedMask(uint32_t mask) {
    const GuestSignalSet set{{mask, 0, 0, 0}};
    Require(_sigprocmask(3, &set, nullptr) == 0);
}

static uint32_t BufferWord(const uint64_t* buffer, size_t offset) {
    uint32_t word = 0;
    memcpy(&word, reinterpret_cast<const unsigned char*>(buffer) + offset, sizeof(word));
    return word;
}

static int JumpBack(int value, uint32_t maskAtSet, uint32_t maskAtJump) {
    uint64_t buffer[12];
    for (auto& word : buffer) word = 0xa5a5a5a5a5a5a5a5ull;
    volatile int jumped = 0;
    SetBlockedMask(maskAtSet);
    const int result = _setjmp(buffer);
    if (jumped == 0) {
        Require(result == 0);
        for (size_t offset = 72; offset < 88; offset += 4) Require(BufferWord(buffer, offset) == Filler);
        Require(BufferWord(buffer, 88) == 0);
        Require(BufferWord(buffer, 92) == Filler);
        jumped = 1;
        SetBlockedMask(maskAtJump);
        _longjmp(buffer, value);
    }
    return result;
}

static int LongjmpToUnderscoreBuffer(uint32_t maskAtSet, uint32_t maskAtJump) {
    uint64_t buffer[12];
    for (auto& word : buffer) word = 0xa5a5a5a5a5a5a5a5ull;
    volatile int jumped = 0;
    SetBlockedMask(maskAtSet);
    const int result = _setjmp(buffer);
    if (jumped == 0) {
        jumped = 1;
        SetBlockedMask(maskAtJump);
        longjmp(buffer, 4);
    }
    return result;
}

static int UnderscoreJumpToSetjmpBuffer(uint32_t maskAtSet, uint32_t maskAtJump) {
    uint64_t buffer[12]{};
    volatile int jumped = 0;
    SetBlockedMask(maskAtSet);
    const int result = setjmp(buffer);
    if (jumped == 0) {
        Require(BufferWord(buffer, 88) == 1);
        jumped = 1;
        SetBlockedMask(maskAtJump);
        _longjmp(buffer, 6);
    }
    return result;
}

static void CheckSignalMask() {
    Require(JumpBack(0, 0x5u, 0x30u) == 1);
    Require(BlockedMask() == 0x30u);
    Require(JumpBack(9, 0x80000009u, 0u) == 9);
    Require(BlockedMask() == 0u);
    Require(JumpBack(-2, 0u, 0x3u) == -2);
    Require(BlockedMask() == 0x3u);
    Require(LongjmpToUnderscoreBuffer(0x5u, 0x40u) == 4);
    Require(BlockedMask() == 0x40u);
    Require(UnderscoreJumpToSetjmpBuffer(0x5u, 0x30u) == 6);
    Require(BlockedMask() == 0x30u);
    SetBlockedMask(0);
}

static unsigned int ReadCsr() {
    unsigned int value = 0;
    asm volatile("stmxcsr %0" : "=m"(value));
    return value;
}

static void WriteCsr(unsigned int value) {
    asm volatile("ldmxcsr %0" : : "m"(value));
}

static unsigned short ControlWord() {
    unsigned short word = 0;
    asm volatile("fnstcw %0" : "=m"(word));
    return word;
}

static void SetControlWord(unsigned short word) {
    asm volatile("fldcw %0" : : "m"(word));
}

static void CheckFloatingPointState() {
    const unsigned int savedCsr = ReadCsr();
    const unsigned short savedWord = ControlWord();
    uint64_t buffer[12]{};
    volatile int jumped = 0;
    WriteCsr((savedCsr & ~0x603fu) | 0x6000u);
    SetControlWord(static_cast<unsigned short>((savedWord & ~0x0300u) | 0x0200u));
    const int result = _setjmp(buffer);
    if (jumped == 0) {
        jumped = 1;
        WriteCsr((savedCsr & ~0x603fu) | 0x0025u);
        SetControlWord(static_cast<unsigned short>(savedWord | 0x0300u));
        _longjmp(buffer, 3);
    }
    const unsigned int csr = ReadCsr();
    const unsigned short word = ControlWord();
    WriteCsr(savedCsr);
    SetControlWord(savedWord);
    Require(result == 3);
    Require((csr & 0x6000u) == 0x6000u);
    Require((csr & 0x3fu) == 0x25u);
    Require((csr & 0x1f80u) == (savedCsr & 0x1f80u));
    Require((word & 0x0300u) == 0x0200u);
}

static void CheckFloatingPointLayout() {
    const unsigned int savedCsr = ReadCsr();
    const unsigned short savedWord = ControlWord();
    WriteCsr((savedCsr & ~0x603fu) | 0x6000u);
    SetControlWord(static_cast<unsigned short>((savedWord & ~0x0300u) | 0x0200u));
    uint64_t plain[12]{};
    const int plainResult = setjmp(plain);
    uint64_t underscore[12]{};
    const int underscoreResult = _setjmp(underscore);
    WriteCsr(savedCsr);
    SetControlWord(savedWord);
    Require(plainResult == 0 && underscoreResult == 0);
    const uint64_t* const buffers[] = {plain, underscore};
    for (const uint64_t* buffer : buffers) {
        Require((BufferWord(buffer, 64) & 0x0300u) == 0x0200u);
        Require((BufferWord(buffer, 68) & 0x6000u) == 0x6000u);
    }
}

extern "C" [[noreturn]] void _start(void*) {
    uint64_t buffer[12]{};
    Require(UnderscoreJumpKeepingCalleeSaved(buffer) == 42);
    CheckSignalMask();
    CheckFloatingPointState();
    CheckFloatingPointLayout();
    exit(0);
}
