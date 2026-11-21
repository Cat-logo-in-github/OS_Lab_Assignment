#ifndef MEMORY_H
#define MEMORY_H
#include "hospital.h"

#define SPACE_CAPACITY 6
typedef enum { FIRST_FIT, BEST_FIT, WORST_FIT } Allocator;
typedef struct {
    Process *slots[SPACE_CAPACITY];
    int occupied;
    int peak;
    int max_fragmentation;
    long double occupied_time;
} MemoryPool;

int memory_allocate(MemoryPool *pool, Process *patient, Allocator allocator);
void memory_release(MemoryPool *pool, Process *patient);
#endif
