%ifdef CONFIG
{
  "RegData": {
    "R8": "0x18000000",
    "R9": "0x128",
    "R10": "0x20",
    "R11": "0x7",
    "R12": "0xf",
    "R13": "0x1"
  }
}
%endif

mov eax, 1
xor ecx, ecx
cpuid
and ecx, 0x18000000
mov r8, rcx

mov eax, 7
xor ecx, ecx
cpuid
and ebx, 0x128
mov r9, rbx

mov eax, 0x80000001
xor ecx, ecx
cpuid
and ecx, 0x20
mov r10, rcx

xor ecx, ecx
xgetbv
mov r11, rax

mov eax, 0x00010000
lzcnt r12d, eax

mov rax, 0x13
mov rdx, 0x2
andn r13, rdx, rax
and r13, 1

hlt
