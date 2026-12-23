#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

static uint64_t state = 0x1234567;

static uint32_t Random(void) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)state;
}

static double Now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static volatile uint64_t sink;

#define MEASURE(name, setup, body)                                   \
    do {                                                             \
        double best = 1e9;                                           \
        for (int trial = 0; trial < trials; ++trial) {               \
            setup;                                                   \
            double start = Now();                                    \
            body;                                                    \
            double elapsed = Now() - start;                          \
            if (elapsed < best) best = elapsed;                      \
        }                                                            \
        printf("%s %.3f\n", name, best * 1e3);                       \
    } while (0)

int main(int argc, char** argv) {
    int trials = argc > 1 ? atoi(argv[1]) : 15;
    const size_t sortCount = 1 << 18;
    Record* sortSource = malloc(sortCount * sizeof(Record));
    Record* sortItems = malloc(sortCount * sizeof(Record));
    for (size_t i = 0; i < sortCount; ++i) sortSource[i] = (Record){Random() % 100000, Random(), 1.0f, 0};
    MEASURE("sort", memcpy(sortItems, sortSource, sortCount * sizeof(Record)), KernelSort(sortItems, sortCount));

    const size_t tableSize = 1 << 21;
    uint64_t* table = malloc(tableSize * sizeof(uint64_t));
    const size_t keyCount = 1 << 20;
    uint32_t* keys = malloc(keyCount * sizeof(uint32_t));
    for (size_t i = 0; i < keyCount; ++i) keys[i] = Random() % (1 << 19);
    MEASURE("hash", memset(table, 0, tableSize * sizeof(uint64_t)), sink = KernelHash(table, tableSize - 1, keys, keyCount));

    const size_t nodeCount = 1 << 16;
    Record* nodes = malloc(nodeCount * sizeof(Record));
    uint32_t* order = malloc(nodeCount * sizeof(uint32_t));
    for (size_t i = 0; i < nodeCount; ++i) order[i] = (uint32_t)i;
    for (size_t i = nodeCount; i-- > 1;) {
        size_t j = Random() % (i + 1);
        uint32_t t = order[i];
        order[i] = order[j];
        order[j] = t;
    }
    for (size_t i = 0; i < nodeCount; ++i) nodes[order[i]] = (Record){0, (uint32_t)i, 0, order[(i + 1) % nodeCount]};
    MEASURE("chase_l2", , sink = KernelChase(nodes, order[0], 1 << 22));

    const size_t vectorCount = 1 << 16;
    float matrix[16];
    for (int i = 0; i < 16; ++i) matrix[i] = (float)(i + 1) * 0.1f;
    float* in = malloc(vectorCount * 16);
    float* out = malloc(vectorCount * 16);
    for (size_t i = 0; i < vectorCount * 4; ++i) in[i] = (float)(Random() % 1000) * 0.01f;
    MEASURE("transform", , for (int r = 0; r < 20; ++r) KernelTransform(matrix, in, out, vectorCount));

    const size_t bodyCount = 1 << 16;
    Body* bodies = malloc(bodyCount * sizeof(Body));
    for (size_t i = 0; i < bodyCount; ++i) bodies[i] = (Body){{0, 10.0f + (float)(i % 50), 0}, {1, 0, 1}, 1.0f + (float)(i % 7), (uint32_t)(i % 13 == 0)};
    MEASURE("bodies", , for (int r = 0; r < 20; ++r) KernelUpdate(bodies, bodyCount, 0.016f));

    const size_t textLength = 1 << 22;
    char* text = malloc(textLength);
    for (size_t i = 0; i < textLength; ++i) text[i] = (Random() % 3 == 0) ? ' ' : (char)('0' + Random() % 10);
    uint32_t* numbers = malloc(textLength * sizeof(uint32_t));
    MEASURE("parse", , sink = KernelParse(text, textLength, numbers, textLength));

    const size_t objectCount = 1 << 16;
    Object* objects = malloc(objectCount * sizeof(Object));
    for (size_t i = 0; i < objectCount; ++i) objects[i] = (Object){i == 0 ? NULL : &objects[Random() % i], {1, 2, 3, 4}, {0}, (uint32_t)(i % 3 == 0), (uint32_t)i};
    MEASURE("hierarchy", , for (int r = 0; r < 20; ++r) KernelHierarchy(objects, objectCount));

    const size_t copyCount = 1 << 18;
    uint64_t* copySource = malloc(copyCount * 8);
    uint64_t* copyDestination = malloc(copyCount * 8);
    for (size_t i = 0; i < copyCount; ++i) copySource[i] = Random();
    MEASURE("copy_l2", , for (int r = 0; r < 20; ++r) KernelCopy(copyDestination, copySource, copyCount));
    return 0;
}
