#include "memory.h"
#include <assert.h>

static void observe(MemoryPool *pool)
{
    /* Sample after every allocation/release, including simultaneous events.
     * Peaks count instantaneous states; utilization instead integrates the
     * occupied count only across positive virtual-time intervals. */
    int largest = 0, run = 0;
    for (int i = 0; i < SPACE_CAPACITY; i++) {
        run = pool->slots[i] == NULL ? run + 1 : 0;
        if (run > largest)
            largest = run;
    }
    int fragmentation = SPACE_CAPACITY - pool->occupied - largest;
    if (fragmentation > pool->max_fragmentation)
        pool->max_fragmentation = fragmentation;
    if (pool->occupied > pool->peak)
        pool->peak = pool->occupied;
}

int memory_allocate(MemoryPool *pool, Process *patient, Allocator allocator)
{
    /* Six explicit slot owners make contiguity, overlap checks, and automatic
     * coalescing visible. A linked free list would add complexity without
     * improving the fixed six-slot Hospital model. Ascending scans and strict
     * size comparisons preserve the lowest-address tie-break for every policy. */
    int chosen = -1, chosen_length = 0;
    for (int i = 0; i < SPACE_CAPACITY;) {
        if (pool->slots[i] != NULL) {
            i++;
            continue;
        }
        int start = i;
        while (i < SPACE_CAPACITY && pool->slots[i] == NULL)
            i++;
        int length = i - start;
        if (length < patient->space_req)
            continue;
        if (chosen == -1 ||
            (allocator == BEST_FIT && length < chosen_length) ||
            (allocator == WORST_FIT && length > chosen_length)) {
            chosen = start;
            chosen_length = length;
        }
        if (allocator == FIRST_FIT)
            break;
    }
    if (chosen == -1)
        return 0;
    for (int i = chosen; i < chosen + patient->space_req; i++) {
        assert(pool->slots[i] == NULL);
        pool->slots[i] = patient;
    }
    patient->space_start = chosen;
    pool->occupied += patient->space_req;
    observe(pool);
    return 1;
}

void memory_release(MemoryPool *pool, Process *patient)
{
    /* Only completion calls this function: waiting for a doctor, preemption,
     * and resource blocking retain the allocation as required by A2/final. */
    for (int i = patient->space_start;
         i < patient->space_start + patient->space_req; i++) {
        assert(i >= 0 && i < SPACE_CAPACITY && pool->slots[i] == patient);
        pool->slots[i] = NULL;
    }
    pool->occupied -= patient->space_req;
    patient->space_start = -1;
    observe(pool);
}
