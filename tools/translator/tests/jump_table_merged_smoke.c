void exit(int code);
int Dispatch(long index, long other);
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".globl Dispatch\n"
    "Dispatch:\n"
    "    cmp rdi, 2\n"
    "    jae DispatchLarge\n"
    "    mov eax, edi\n"
    "    and eax, 1\n"
    "DispatchMerge:\n"
    "    test rsi, rsi\n"
    "    je DispatchInside\n"
    "    mov eax, 99\n"
    "    ret\n"
    "DispatchLarge:\n"
    "    mov eax, edi\n"
    "    jmp DispatchMerge\n"
    "DispatchInside:\n"
    "    lea rcx, [rip + DispatchTable]\n"
    "    movsxd rax, dword ptr [rcx + rax * 4]\n"
    "    add rax, rcx\n"
    "    jmp rax\n"
    "DispatchA:\n"
    "    mov eax, 1\n"
    "    ret\n"
    "DispatchB:\n"
    "    mov eax, 2\n"
    "    ret\n"
    "DispatchC:\n"
    "    mov eax, 3\n"
    "    ret\n"
    "DispatchD:\n"
    "    mov eax, 4\n"
    "    ret\n"
    "DispatchE:\n"
    "    mov eax, 5\n"
    "    ret\n"
    ".section .rodata\n"
    ".p2align 2\n"
    "DispatchTable:\n"
    "    .long DispatchA - DispatchTable, DispatchB - DispatchTable, DispatchC - DispatchTable\n"
    "    .long DispatchD - DispatchTable, DispatchE - DispatchTable\n"
    ".text\n"
    ".att_syntax prefix\n");
void _start(void* block) {
    (void)block;
    int sum = 0;
    for (long index = 0; index < 5; ++index) sum += Dispatch(index, 0);
    exit(sum);
}
