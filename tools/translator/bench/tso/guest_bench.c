#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t key;
    uint32_t value;
    float weight;
    uint32_t next;
} Record;

typedef struct {
    float position[3];
    float velocity[3];
    float mass;
    uint32_t flags;
} Body;

typedef struct Object {
    struct Object* parent;
    float local[4];
    float world[4];
    uint32_t dirty;
    uint32_t id;
} Object;

void KernelSort(Record* items, size_t count);
uint64_t KernelHash(uint64_t* table, size_t mask, const uint32_t* keys, size_t count);
uint64_t KernelChase(const Record* nodes, uint32_t start, size_t steps);
void KernelTransform(const float* matrix, const float* in, float* out, size_t count);
void KernelUpdate(Body* bodies, size_t count, float step);
size_t KernelParse(const char* text, size_t length, uint32_t* numbers, size_t capacity);
void KernelHierarchy(Object* objects, size_t count);
void KernelCopy(uint64_t* destination, const uint64_t* source, size_t count);

unsigned long long BenchNow(void);
void BenchReport(const char* name, unsigned long long nanoseconds);
void exit(int code);
void BenchCheck(const char* name, unsigned long long value);

#define SORT_COUNT (1 << 18)
#define TABLE_SIZE (1 << 21)
#define KEY_COUNT (1 << 20)
#define NODE_COUNT (1 << 16)
#define VECTOR_COUNT (1 << 16)
#define BODY_COUNT (1 << 16)
#define TEXT_LENGTH (1 << 22)
#define OBJECT_COUNT (1 << 16)
#define COPY_COUNT (1 << 18)
#define TRIALS 9

static Record sortSource[SORT_COUNT], sortItems[SORT_COUNT];
static uint64_t table[TABLE_SIZE];
static uint32_t keys[KEY_COUNT];
static Record nodes[NODE_COUNT];
static uint32_t order[NODE_COUNT];
static float in[VECTOR_COUNT * 4], out[VECTOR_COUNT * 4];
static Body bodies[BODY_COUNT];
static char text[TEXT_LENGTH];
static uint32_t numbers[TEXT_LENGTH / 2];
static Object objects[OBJECT_COUNT];
static uint64_t copySource[COPY_COUNT], copyDestination[COPY_COUNT];
static volatile uint64_t sink;
static uint64_t state = 0x1234567;

static uint64_t Digest(const void* data, size_t bytes) {
    const unsigned char* p = (const unsigned char*)data;
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < bytes; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

static uint32_t Random(void) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)state;
}

#define MEASURE(name, setup, body)                                           \
    do {                                                                     \
        unsigned long long best = ~0ull;                                     \
        for (int trial = 0; trial < TRIALS; ++trial) {                       \
            setup;                                                           \
            unsigned long long start = BenchNow();                           \
            body;                                                            \
            unsigned long long elapsed = BenchNow() - start;                 \
            if (elapsed < best) best = elapsed;                              \
        }                                                                    \
        BenchReport(name, best);                                             \
    } while (0)

void _start(void* block) {
    (void)block;
    for (size_t i = 0; i < SORT_COUNT; ++i) {
        sortSource[i].key = Random() % 100000;
        sortSource[i].value = Random();
        sortSource[i].weight = 1.0f;
        sortSource[i].next = 0;
    }
    MEASURE("sort", for (size_t i = 0; i < SORT_COUNT; ++i) sortItems[i] = sortSource[i], KernelSort(sortItems, SORT_COUNT));
    for (size_t i = 0; i < KEY_COUNT; ++i) keys[i] = Random() % (1 << 19);
    MEASURE("hash", for (size_t i = 0; i < TABLE_SIZE; ++i) table[i] = 0, sink = KernelHash(table, TABLE_SIZE - 1, keys, KEY_COUNT));
    for (size_t i = 0; i < NODE_COUNT; ++i) order[i] = (uint32_t)i;
    for (size_t i = NODE_COUNT; i-- > 1;) {
        size_t j = Random() % (i + 1);
        uint32_t t = order[i];
        order[i] = order[j];
        order[j] = t;
    }
    for (size_t i = 0; i < NODE_COUNT; ++i) {
        nodes[order[i]].value = (uint32_t)i;
        nodes[order[i]].next = order[(i + 1) % NODE_COUNT];
    }
    MEASURE("chase_l2", , sink = KernelChase(nodes, order[0], 1 << 22));
    float matrix[16];
    for (int i = 0; i < 16; ++i) matrix[i] = (float)(i + 1) * 0.1f;
    for (size_t i = 0; i < VECTOR_COUNT * 4; ++i) in[i] = (float)(Random() % 1000) * 0.01f;
    MEASURE("transform", , for (int r = 0; r < 20; ++r) KernelTransform(matrix, in, out, VECTOR_COUNT));
    for (size_t i = 0; i < BODY_COUNT; ++i) {
        bodies[i].position[0] = 0;
        bodies[i].position[1] = 10.0f + (float)(i % 50);
        bodies[i].position[2] = 0;
        bodies[i].velocity[0] = 1;
        bodies[i].velocity[1] = 0;
        bodies[i].velocity[2] = 1;
        bodies[i].mass = 1.0f + (float)(i % 7);
        bodies[i].flags = (uint32_t)(i % 13 == 0);
    }
    MEASURE("bodies", , for (int r = 0; r < 20; ++r) KernelUpdate(bodies, BODY_COUNT, 0.016f));
    for (size_t i = 0; i < TEXT_LENGTH; ++i) text[i] = (Random() % 3 == 0) ? ' ' : (char)('0' + Random() % 10);
    MEASURE("parse", , sink = KernelParse(text, TEXT_LENGTH, numbers, TEXT_LENGTH / 2));
    for (size_t i = 0; i < OBJECT_COUNT; ++i) {
        objects[i].parent = i == 0 ? NULL : &objects[Random() % i];
        for (int k = 0; k < 4; ++k) objects[i].local[k] = (float)(k + 1);
        objects[i].dirty = (uint32_t)(i % 3 == 0);
        objects[i].id = (uint32_t)i;
    }
    MEASURE("hierarchy", , for (int r = 0; r < 20; ++r) KernelHierarchy(objects, OBJECT_COUNT));
    for (size_t i = 0; i < COPY_COUNT; ++i) copySource[i] = Random();
    MEASURE("copy_l2", , for (int r = 0; r < 20; ++r) KernelCopy(copyDestination, copySource, COPY_COUNT));
    BenchCheck("sort", Digest(sortItems, sizeof sortItems));
    BenchCheck("hash", Digest(table, sizeof table));
    BenchCheck("transform", Digest(out, sizeof out));
    BenchCheck("bodies", Digest(bodies, sizeof bodies));
    BenchCheck("parse", Digest(numbers, sizeof numbers));
    uint64_t world = 0;
    for (size_t i = 0; i < OBJECT_COUNT; ++i) world ^= Digest(objects[i].world, sizeof objects[i].world + sizeof objects[i].dirty) + i;
    BenchCheck("hierarchy", world);
    BenchCheck("copy", Digest(copyDestination, sizeof copyDestination));
    BenchCheck("sink", sink);
    exit(0);
}

#ifdef HOST_REFERENCE
int main(void) {
    _start(0);
    return 0;
}
#endif
