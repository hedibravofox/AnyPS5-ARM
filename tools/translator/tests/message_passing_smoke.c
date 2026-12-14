typedef unsigned long long u64;

void exit(int);
int scePthreadCreate(void** thread, const void* attr, void* (*entry)(void*), void* arg, const char* name);
int scePthreadJoin(void* thread, void** value);

#define ROUNDS 400000ull

struct Slot {
    volatile u64 payload[8];
    volatile u64 sequence;
    volatile u64 acknowledged;
    volatile u64* volatile published;
};

static struct Slot slot;
static volatile u64 shared[ROUNDS % 64 + 64];
static u64 stale;

static u64 read_sequence(void) {
    return slot.sequence;
}

static int reached(u64 round) {
    return slot.sequence >= round;
}

static u64 (*volatile sequence_now)(void) = read_sequence;
static int (*volatile arrived)(u64) = reached;

static void* producer(void* unused) {
    (void)unused;
    for (u64 round = 1; round <= ROUNDS; ++round) {
        for (int i = 0; i < 8; ++i) slot.payload[i] = round;
        shared[round % 64] = round;
        slot.published = &shared[round % 64];
        slot.sequence = round;
        while (slot.acknowledged != round) {
        }
    }
    return 0;
}

static void consume(u64 round) {
    for (int i = 0; i < 8; ++i) {
        if (slot.payload[i] < round) ++stale;
    }
    if (*slot.published < round) ++stale;
    slot.acknowledged = round;
}

void _start(void* unused) {
    (void)unused;
    void* thread = 0;
    if (scePthreadCreate(&thread, 0, producer, 0, "producer") != 0) exit(2);
    for (u64 round = 1; round <= ROUNDS; ++round) {
        if (round % 3 == 0) {
            while (sequence_now() < round) {
            }
        } else if (round % 3 == 1) {
            while (!arrived(round)) {
            }
        } else {
            int ready;
            do {
                ready = slot.sequence >= round;
            } while (!ready);
        }
        consume(round);
    }
    scePthreadJoin(thread, 0);
    exit(stale == 0 ? 0 : 1);
}
