struct Cvtvec {
    unsigned page;
    unsigned maxBytes;
    unsigned char reserved[32];
};

struct Cvtvec _Getcvt(void);
void* _ZSt17current_exceptionv(void** result);
void exit(int code);

void _start(void* block) {
    (void)block;
    struct Cvtvec vector;
    for (unsigned i = 0; i < sizeof vector.reserved; ++i) vector.reserved[i] = 0xa5;
    vector = _Getcvt();
    int failed = 0;
    if (vector.page != 1 || vector.maxBytes != 1) failed |= 1;
    if (vector.reserved[0] != 0 || vector.reserved[31] != 0) failed |= 2;
    void* slot = &vector;
    void* returned = _ZSt17current_exceptionv(&slot);
    if (returned != (void*)&slot) failed |= 4;
    if (slot != 0) failed |= 8;
    exit(failed);
}
