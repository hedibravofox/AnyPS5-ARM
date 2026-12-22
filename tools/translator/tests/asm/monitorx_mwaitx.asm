%ifdef CONFIG
{
  "RegData": {
    "RAX": "0x0",
    "RBX": "0x40",
    "RCX": "0x2",
    "RDX": "0x0",
    "R8": "0x7"
  }
}
%endif

mov rsp, 0xe0001000
mov r15, 0xe0000000
mov qword [r15], 7
mov rax, r15
xor ecx, ecx
xor edx, edx
monitorx
mov ebx, 0x40
mov ecx, 2
xor eax, eax
mwaitx
mov r8, [r15]
hlt
