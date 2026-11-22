#ifndef MEMORY_H
#define MEMORY_H
#include "hospital.h"

#define SPACE_CAPACITY 6
#define MAX_SPACE_CAPACITY 256
typedef enum { FIRST_FIT, BEST_FIT, WORST_FIT, NEXT_FIT, RANDOM_FIT } Allocator;
typedef struct {
    Process *slots[MAX_SPACE_CAPACITY];
    int capacity; /* Zero means the unchanged six-slot baseline. */
    int cursor;
    uint64_t random_state;
    uint64_t search_steps;
    int compactions;
    int moved_slots;
    int occupied;
    int peak;
    int max_fragmentation;
    long double occupied_time;
} MemoryPool;

int memory_allocate(MemoryPool *pool, Process *patient, Allocator allocator);
void memory_release(MemoryPool *pool, Process *patient);
int memory_capacity(const MemoryPool *pool);
int memory_location(MemoryPool *pool, int request, Allocator allocator);
void memory_compact(MemoryPool *pool);
#endif
