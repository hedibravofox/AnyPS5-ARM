void exit(int code);
int Dispatch(long index);
extern int DispatchTable[3];
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".globl Dispatch\n"
    "Dispatch:\n"
    "    cmp rdi, 1\n"
    "    ja DispatchLast\n"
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
    "DispatchLast:\n"
    "    mov eax, 4\n"
    "    ret\n"
    ".data\n"
    ".p2align 2\n"
    ".globl DispatchTable\n"
    "DispatchTable:\n"
    "    .long DispatchA - DispatchTable, DispatchB - DispatchTable, DispatchLast - DispatchTable\n"
    ".text\n"
    ".att_syntax prefix\n");
void _start(void* block) {
    (void)block;
    int result = Dispatch(0) + Dispatch(1);
    DispatchTable[0] = DispatchTable[2];
    exit(result + Dispatch(0));
}
