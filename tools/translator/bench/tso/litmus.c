#include <stdint.h>

void BenchCheck(const char* name, unsigned long long value);
unsigned long long BenchSpawn(void (*entry)(void*), void* argument);
void BenchJoin(unsigned long long thread);
void exit(int code);

#define ROUNDS 2000000

typedef struct {
    volatile uint64_t data[4];
    char pad0[64];
    volatile uint64_t flag;
    char pad1[64];
    volatile uint64_t ack;
    char pad2[64];
    volatile uint64_t* volatile published;
    char pad3[64];
    uint64_t objects[2][8];
    uint64_t stale;
} Shared;

static Shared shared;

static void BranchWriter(void* argument) {
    (void)argument;
    for (uint64_t s = 1; s <= ROUNDS; ++s) {
        shared.data[0] = s;
        shared.data[1] = s;
        shared.data[2] = s;
        shared.data[3] = s;
        shared.flag = s;
        while (shared.ack != s) {
        }
    }
}

static void BranchReader(void* argument) {
    (void)argument;
    uint64_t stale = 0;
    for (uint64_t s = 1; s <= ROUNDS; ++s) {
        while (shared.flag != s) {
        }
        stale += (shared.data[0] != s) + (shared.data[3] != s);
        shared.ack = s;
    }
    shared.stale = stale;
}

static void PollReader(void* argument) {
    (void)argument;
    uint64_t stale = 0;
    for (uint64_t s = 1; s <= ROUNDS; ++s) {
        for (;;) {
            uint64_t f = shared.flag;
            uint64_t d = shared.data[1];
            if (f == s) {
                stale += d < s && shared.data[2] < s;
                break;
            }
        }
        shared.ack = s;
    }
    shared.stale = stale;
}

static void PointerWriter(void* argument) {
    (void)argument;
    for (uint64_t s = 1; s <= ROUNDS; ++s) {
        uint64_t* object = shared.objects[s & 1];
        for (int i = 0; i < 8; ++i) object[i] = s;
        shared.published = object;
        while (shared.ack != s) {
        }
    }
}

static void PointerReader(void* argument) {
    (void)argument;
    uint64_t stale = 0;
    for (uint64_t s = 1; s <= ROUNDS; ++s) {
        volatile uint64_t* object;
        do {
            object = shared.published;
        } while (object == 0 || object[0] != s);
        stale += object[7] != s;
        shared.published = 0;
        shared.ack = s;
    }
    shared.stale = stale;
}

static void Run(const char* name, void (*writer)(void*), void (*reader)(void*)) {
    shared.flag = 0;
    shared.ack = 0;
    shared.published = 0;
    shared.stale = 0;
    for (int i = 0; i < 4; ++i) shared.data[i] = 0;
    unsigned long long a = BenchSpawn(reader, 0);
    unsigned long long b = BenchSpawn(writer, 0);
    BenchJoin(a);
    BenchJoin(b);
    BenchCheck(name, shared.stale);
}

void _start(void* block) {
    (void)block;
    Run("mp_branch_stale", BranchWriter, BranchReader);
    Run("mp_poll_stale", BranchWriter, PollReader);
    Run("mp_pointer_stale", PointerWriter, PointerReader);
    exit(0);
}

#ifdef HOST_REFERENCE
int main(void) {
    _start(0);
    return 0;
}
#endif
