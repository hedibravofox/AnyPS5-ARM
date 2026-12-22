void exit(int code);
int Dispatch(long index, long distance);
extern const int DispatchDistance;
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".globl Dispatch\n"
    "Dispatch:\n"
    "    cmp edi, 2\n"
    "    ja DispatchComputed\n"
    "    mov eax, edi\n"
    "    lea rcx, [rip + DispatchTable]\n"
    "    movsxd rax, dword ptr [rcx + rax * 4]\n"
    "    add rax, rcx\n"
    "    jmp rax\n"
    "DispatchA:\n"
    "    mov eax, 1\n"
    "    ret\n"
    "DispatchB:\n"
    "    mov eax, 2\n"
    "    jmp DispatchLast\n"
    "DispatchC:\n"
    "    mov eax, 4\n"
    "    ret\n"
    "DispatchComputed:\n"
    "    lea rcx, [rip + DispatchA]\n"
    "    add rcx, rsi\n"
    "    mov eax, 8\n"
    "    jmp rcx\n"
    "DispatchLast:\n"
    "    add eax, 16\n"
    "    ret\n"
    ".section .rodata\n"
    ".p2align 2\n"
    "DispatchTable:\n"
    "    .long DispatchA - DispatchTable, DispatchB - DispatchTable, DispatchC - DispatchTable\n"
    ".globl DispatchDistance\n"
    "DispatchDistance:\n"
    "    .long DispatchLast - DispatchA\n"
    ".text\n"
    ".att_syntax prefix\n");
void _start(void* block) {
    (void)block;
    exit(Dispatch(0, 0) + Dispatch(1, 0) + Dispatch(2, 0) + Dispatch(3, DispatchDistance));
}
