typedef unsigned long u64;

typedef struct {
    void* start;
    u64 offset;
    u64 length;
    char protection;
    char type;
    short reserved;
    int operation;
} BatchEntry;

int sceKernelAllocateMainDirectMemory(u64 length, u64 alignment, int type, long* offset);
int sceKernelMapDirectMemory(void** address, u64 length, int protection, int flags, long offset, u64 alignment);
int sceKernelBatchMap2(BatchEntry* entries, int count, int* done, int flags);
int sceKernelMunmap(void* address, u64 length);
void exit(int code);

enum { Page = 0x10000, ReadWrite = 3, Fixed = 0x10, MapDirect = 0 };

static const u64 addresses[] = {0x7000000000, 0x75b1400000, 0xfbffff0000};
enum { Count = sizeof(addresses) / sizeof(addresses[0]) };

static int Usable(u64 address, u64 value) {
    volatile u64* first = (volatile u64*)address;
    volatile u64* last = (volatile u64*)(address + Page - 8);
    *first = value;
    *last = ~value;
    return *first == value && *last == ~value;
}

void _start(void* block) {
    (void)block;
    long offset = 0;
    if (sceKernelAllocateMainDirectMemory(Page * Count, Page, 0, &offset) != 0) exit(1);
    for (int i = 0; i < Count; ++i) {
        void* address = (void*)addresses[i];
        if (sceKernelMapDirectMemory(&address, Page, ReadWrite, Fixed, offset + i * Page, 0) != 0) exit(2);
        if ((u64)address != addresses[i] || !Usable(addresses[i], 0x1234567890abcdef + i)) exit(3);
        if (sceKernelMunmap(address, Page) != 0) exit(4);
    }
    BatchEntry entries[Count];
    for (int i = 0; i < Count; ++i) entries[i] = (BatchEntry){(void*)addresses[i], offset + i * Page, Page, ReadWrite, 0, 0, MapDirect};
    int done = 0;
    if (sceKernelBatchMap2(entries, Count, &done, Fixed) != 0 || done != Count) exit(5);
    for (int i = 0; i < Count; ++i) {
        if (!Usable(addresses[i], 0xfedcba0987654321 - i)) exit(6);
    }
    exit(0);
}
