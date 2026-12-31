/* The counting and failing allocator of the GPU tests (GPU-013), and the value
 * they poison out-pointers with. */
#ifndef NAYLA_TESTS_GPU_TRACKER_H
#define NAYLA_TESTS_GPU_TRACKER_H

#include <stdint.h>

#include "src/core/allocator.h"

/* A non-NULL address to poison out-pointers with. It is never dereferenced. */
static char poison;
#define POISON(Type) ((Type *)(void *)&poison)

#define TRACK_CAPACITY 16

/* Counts every block and fails the `fail_at`th allocation (0: none). */
typedef struct {
    uint32_t allocs, fail_at, foreign_frees;
    void *live[TRACK_CAPACITY];
    uint32_t live_count;
} Tracker;

static inline void *tracked_alloc(const EngineAllocator *allocator, size_t size, size_t alignment) {
    Tracker *tracker = allocator->user_data;
    if (++tracker->allocs == tracker->fail_at) {
        return NULL;
    }
    void *memory = engine_alloc(engine_default_allocator(), size, alignment);
    for (size_t i = 0; memory && i < TRACK_CAPACITY; i++) {
        if (!tracker->live[i]) {
            tracker->live[i] = memory;
            tracker->live_count++;
            return memory;
        }
    }
    engine_free(engine_default_allocator(), memory);
    return NULL;
}

static inline void tracked_free(const EngineAllocator *allocator, void *memory) {
    Tracker *tracker = allocator->user_data;
    for (size_t i = 0; i < TRACK_CAPACITY; i++) {
        if (memory && tracker->live[i] == memory) {
            tracker->live[i] = NULL;
            tracker->live_count--;
            engine_free(engine_default_allocator(), memory);
            return;
        }
    }
    tracker->foreign_frees++;
}

#endif
