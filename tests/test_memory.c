#include "memory.h"
#include <assert.h>
#include <stdio.h>

/* Direct hole-placement tests complement the end-to-end tick oracle: they
 * distinguish policies even where all three happen to produce equal metrics. */
int main(void)
{
    Process occupied = {0}, request = {.space_req = 1};
    for (int algorithm = FIRST_FIT; algorithm <= WORST_FIT; algorithm++) {
        MemoryPool pool = {0};
        pool.slots[3] = &occupied; /* holes: (0,3), (4,2) */
        pool.occupied = 1;
        assert(memory_allocate(&pool, &request, algorithm));
        assert(request.space_start == (algorithm == BEST_FIT ? 4 : 0));
        memory_release(&pool, &request);

        pool = (MemoryPool){0};
        pool.slots[2] = &occupied; /* holes: (0,2), (3,3) */
        pool.occupied = 1;
        assert(memory_allocate(&pool, &request, algorithm));
        assert(request.space_start == (algorithm == WORST_FIT ? 3 : 0));

        pool = (MemoryPool){0};
        pool.slots[2] = pool.slots[5] = &occupied; /* two equal holes */
        pool.occupied = 2;
        assert(memory_allocate(&pool, &request, algorithm));
        assert(request.space_start == 0);
    }
    MemoryPool pool = {0};
    Process a = {.space_req=2}, b = {.space_req=2}, c = {.space_req=2};
    assert(memory_allocate(&pool,&a,FIRST_FIT));
    assert(memory_allocate(&pool,&b,FIRST_FIT));
    assert(memory_allocate(&pool,&c,FIRST_FIT));
    assert(pool.occupied == 6 && pool.peak == 6);
    memory_release(&pool,&b);
    memory_release(&pool,&a);
    Process combined = {.space_req=4};
    assert(memory_allocate(&pool,&combined,BEST_FIT));
    assert(combined.space_start == 0); /* adjacent releases coalesce */
    memory_release(&pool,&combined);
    memory_release(&pool,&c);
    assert(pool.occupied == 0);
    Process full = {.space_req=6};
    assert(memory_allocate(&pool,&full,WORST_FIT));
    assert(!memory_allocate(&pool,&request,FIRST_FIT));
    memory_release(&pool,&full);
    puts("Memory placement, tie-breaking, exact fit, and coalescing checks passed");
    return 0;
}
