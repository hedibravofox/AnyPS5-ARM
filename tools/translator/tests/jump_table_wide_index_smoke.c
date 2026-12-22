void exit(int code);
int Dispatch(long index);
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".globl Dispatch\n"
    "Dispatch:\n"
    "    cmp edi, 1\n"
    "    ja DispatchDefault\n"
    "    lea rcx, [rip + DispatchTable]\n"
    "    movsxd rax, dword ptr [rcx + rdi * 4]\n"
    "    add rax, rcx\n"
    "    jmp rax\n"
    "DispatchA:\n"
    "    mov eax, 1\n"
    "    ret\n"
    "DispatchB:\n"
    "    mov eax, 2\n"
    "    ret\n"
    "DispatchDefault:\n"
    "    mov eax, 4\n"
    "    ret\n"
    ".section .rodata\n"
    ".p2align 2\n"
    "DispatchTable:\n"
    "    .long DispatchA - DispatchTable, DispatchB - DispatchTable\n"
    ".text\n"
    ".att_syntax prefix\n");
void _start(void* block) {
    (void)block;
    exit(Dispatch(0) + Dispatch(1) + Dispatch(2));
}
