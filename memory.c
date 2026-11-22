#include "memory.h"
#include <assert.h>

static void observe(MemoryPool *pool)
{
    /* Sample after every allocation/release, including simultaneous events.
     * Peaks count instantaneous states; utilization instead integrates the
     * occupied count only across positive virtual-time intervals. */
    int largest = 0, run = 0;
    for (int i = 0; i < memory_capacity(pool); i++) {
        run = pool->slots[i] == NULL ? run + 1 : 0;
        if (run > largest)
            largest = run;
    }
    int fragmentation = memory_capacity(pool) - pool->occupied - largest;
    if (fragmentation > pool->max_fragmentation)
        pool->max_fragmentation = fragmentation;
    if (pool->occupied > pool->peak)
        pool->peak = pool->occupied;
}

int memory_capacity(const MemoryPool *pool)
{
    return pool->capacity > 0 ? pool->capacity : SPACE_CAPACITY;
}

int memory_location(MemoryPool *pool, int request, Allocator allocator)
{
    int chosen = -1, chosen_length = 0, suitable = 0;
    int cap = memory_capacity(pool);
    for (int i = 0; i < cap;) {
        pool->search_steps++;
        if (pool->slots[i] != NULL) {
            i++;
            continue;
        }
        int start = i;
        while (i < memory_capacity(pool) && pool->slots[i] == NULL)
            i++;
        int length = i - start;
        if (length < request)
            continue;
        suitable++;
        if (allocator == NEXT_FIT) {
            int location = start < pool->cursor ? pool->cursor : start;
            if (location + request <= start + length &&
                (chosen < pool->cursor || chosen == -1 || location < chosen))
                chosen = location;
            else if (start + request <= start + length && chosen == -1)
                chosen = start;
            continue;
        }
        if (allocator == RANDOM_FIT) {
            /* Reservoir sampling selects a hole uniformly without allocating a
             * second list. Its private seed keeps experimental runs repeatable. */
            uint64_t state = pool->random_state ? pool->random_state : 1;
            state ^= state << 13; state ^= state >> 7; state ^= state << 17;
            pool->random_state = state;
            if (state % (uint64_t)suitable == 0)
                chosen = start;
            continue;
        }
        if (chosen == -1 ||
            (allocator == BEST_FIT && length < chosen_length) ||
            (allocator == WORST_FIT && length > chosen_length)) {
            chosen = start;
            chosen_length = length;
        }
        if (allocator == FIRST_FIT)
            break;
    }
    return chosen;
}

int memory_allocate(MemoryPool *pool, Process *patient, Allocator allocator)
{
    /* The standard three policies keep their original scan and tie-breaking.
     * Experimental policies use the same occupancy map and ownership checks. */
    int chosen = memory_location(pool, patient->space_req, allocator);
    if (chosen == -1)
        return 0;
    for (int i = chosen; i < chosen + patient->space_req; i++) {
        assert(pool->slots[i] == NULL);
        pool->slots[i] = patient;
    }
    pool->cursor = (chosen + patient->space_req) % memory_capacity(pool);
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
        assert(i >= 0 && i < memory_capacity(pool) && pool->slots[i] == patient);
        pool->slots[i] = NULL;
    }
    pool->occupied -= patient->space_req;
    patient->space_start = -1;
    observe(pool);
}

void memory_compact(MemoryPool *pool)
{
    /* Move simulated slot ownership, not C object addresses. Queue/worker
     * pointers remain valid; only the coordinator changes bed locations. */
    int destination = 0;
    Process *last = NULL;
    for (int i = 0; i < memory_capacity(pool); i++) {
        Process *owner = pool->slots[i];
        if (owner == NULL)
            continue;
        if (owner != last)
            owner->space_start = destination;
        last = owner;
        if (destination != i)
            pool->moved_slots++;
        pool->slots[destination++] = owner;
    }
    for (int i = destination; i < memory_capacity(pool); i++)
        pool->slots[i] = NULL;
    pool->cursor = destination % memory_capacity(pool);
    pool->compactions++;
    observe(pool);
}
