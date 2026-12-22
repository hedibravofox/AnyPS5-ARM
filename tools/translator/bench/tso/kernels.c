#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t key;
    uint32_t value;
    float weight;
    uint32_t next;
} Record;

static int Less(const Record* a, const Record* b) {
    return a->key < b->key || (a->key == b->key && a->value < b->value);
}

static void SiftDown(Record* items, size_t start, size_t end) {
    size_t root = start;
    while (root * 2 + 1 < end) {
        size_t child = root * 2 + 1;
        if (child + 1 < end && Less(&items[child], &items[child + 1])) ++child;
        if (!Less(&items[root], &items[child])) return;
        Record swap = items[root];
        items[root] = items[child];
        items[child] = swap;
        root = child;
    }
}

void KernelSort(Record* items, size_t count) {
    for (size_t start = count / 2; start-- > 0;) SiftDown(items, start, count);
    for (size_t end = count; end-- > 1;) {
        Record swap = items[0];
        items[0] = items[end];
        items[end] = swap;
        SiftDown(items, 0, end);
    }
}

uint64_t KernelHash(uint64_t* table, size_t mask, const uint32_t* keys, size_t count) {
    uint64_t found = 0;
    for (size_t i = 0; i < count; ++i) {
        uint64_t key = keys[i] | 1u;
        size_t slot = (size_t)((key * 0x9e3779b97f4a7c15ull) >> 20) & mask;
        for (;;) {
            uint64_t held = table[slot];
            if (held == key) {
                ++found;
                break;
            }
            if (held == 0) {
                table[slot] = key;
                break;
            }
            slot = (slot + 1) & mask;
        }
    }
    return found;
}

uint64_t KernelChase(const Record* nodes, uint32_t start, size_t steps) {
    uint64_t sum = 0;
    uint32_t at = start;
    for (size_t i = 0; i < steps; ++i) {
        sum += nodes[at].value;
        at = nodes[at].next;
    }
    return sum;
}

void KernelTransform(const float* matrix, const float* in, float* out, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        const float* v = in + i * 4;
        float* o = out + i * 4;
        for (int r = 0; r < 4; ++r) o[r] = matrix[r * 4 + 0] * v[0] + matrix[r * 4 + 1] * v[1] + matrix[r * 4 + 2] * v[2] + matrix[r * 4 + 3] * v[3];
    }
}

typedef struct {
    float position[3];
    float velocity[3];
    float mass;
    uint32_t flags;
} Body;

void KernelUpdate(Body* bodies, size_t count, float step) {
    for (size_t i = 0; i < count; ++i) {
        Body* body = &bodies[i];
        if (body->flags & 1u) continue;
        float drag = 1.0f - 0.01f * body->mass;
        for (int k = 0; k < 3; ++k) {
            body->velocity[k] = body->velocity[k] * drag - (k == 1 ? 9.8f * step : 0.0f);
            body->position[k] += body->velocity[k] * step;
        }
        if (body->position[1] < 0.0f) {
            body->position[1] = 0.0f;
            body->velocity[1] = -body->velocity[1] * 0.5f;
            body->flags |= 2u;
        }
    }
}

size_t KernelParse(const char* text, size_t length, uint32_t* numbers, size_t capacity) {
    size_t count = 0;
    uint32_t value = 0;
    int inNumber = 0;
    for (size_t i = 0; i < length && count < capacity; ++i) {
        char c = text[i];
        if (c >= '0' && c <= '9') {
            value = value * 10 + (uint32_t)(c - '0');
            inNumber = 1;
        } else if (inNumber) {
            numbers[count++] = value;
            value = 0;
            inNumber = 0;
        }
    }
    return count;
}

typedef struct Object {
    struct Object* parent;
    float local[4];
    float world[4];
    uint32_t dirty;
    uint32_t id;
} Object;

void KernelHierarchy(Object* objects, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        Object* object = &objects[i];
        Object* parent = object->parent;
        if (parent == NULL) {
            for (int k = 0; k < 4; ++k) object->world[k] = object->local[k];
        } else {
            for (int k = 0; k < 4; ++k) object->world[k] = parent->world[k] + object->local[k];
        }
        object->dirty = parent != NULL && parent->dirty;
    }
}

void KernelCopy(uint64_t* destination, const uint64_t* source, size_t count) {
    for (size_t i = 0; i < count; ++i) destination[i] = source[i] ^ (source[i] >> 7);
}
