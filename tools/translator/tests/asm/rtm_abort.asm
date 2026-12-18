%ifdef CONFIG
{
  "RegData": {
    "RAX": "0x0",
    "R8": "0x2",
    "R9": "0x40",
    "R10": "0x5"
  }
}
%endif

mov rsp, 0xe0001000
mov rax, -1
mov r8, 1
xbegin .aborted
mov r8, 3
xend
jmp .after
.aborted:
mov r8, 2
.after:

xabort 0x11

mov r11, 0x8d5
push r11
popfq
xtest
pushfq
pop r9
and r9, 0x8d5

mov r10, 5
hlt
