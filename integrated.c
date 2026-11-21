#define _POSIX_C_SOURCE 200809L
#include "integrated.h"
#include <assert.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int arrival_compare(const void *left, const void *right)
{
    const Process *a = *(Process *const *)left;
    const Process *b = *(Process *const *)right;
    return fcfs_better(a, b) ? -1 : fcfs_better(b, a) ? 1 : 0;
}

static int action_due(const Process *p)
{
    return p->action_next < p->action_count &&
        p->actions[p->action_next].offset == p->service - p->remaining;
}

static int apply_batch(WorkerPool *workers, Process **jobs, int count,
                        DoctorSlot doctors[DOCTORS], ReadySet *ready, int64_t time)
{
    workers_batch(workers, jobs, count, time);
    for (int i = 0; i < count; i++) {
        Process *p = jobs[i];
        if (workers->results[i] < 0) {
            fprintf(stderr, "Invalid resource ownership transition for %s\n", p->id);
            return 0;
        }
        if (workers->results[i] == 1 && p->state == RUNNING) {
            doctors[p->doctor].patient = NULL;
            p->doctor = -1;
            p->state = BLOCKED_RESOURCE;
            p->blocked_since = time;
        } else if (workers->results[i] == 0 && p->state == BLOCKED_RESOURCE) {
            p->resource_wait += time - p->blocked_since;
            p->state = READY;
            ready->items[ready->count++] = p;
            resource_trace(workers->system, time, p, "UNBLOCK", "-");
        }
    }
    return 1;
}

int run_integrated(Workload *workload, Algorithm scheduler, Allocator allocator,
                   MemoryPool *memory)
{
    /* The coordinator exclusively owns the virtual clock, process states,
     * memory pool, and doctor assignments. Workers receive immutable batch
     * inputs, mutate resource/action state under a mutex, and publish results
     * through a condition-variable rendezvous before the coordinator reads it.
     * This keeps A2 baselines reproducible while executing real resource work
     * on two OS threads. A blocked patient does not occupy a worker or doctor. */
    int n = workload->count;
    Process **arrival_order = calloc((size_t)n, sizeof(*arrival_order));
    ReadySet ready = {.items = calloc((size_t)n, sizeof(*ready.items)), .count = 0};
    if (arrival_order == NULL || ready.items == NULL) {
        fprintf(stderr, "Out of memory while preparing simulation\n");
        free(arrival_order);
        free(ready.items);
        return 0;
    }
    for (int i = 0; i < n; i++)
        arrival_order[i] = &workload->patients[i];
    qsort(arrival_order, (size_t)n, sizeof(*arrival_order), arrival_compare);
    DoctorSlot doctors[DOCTORS] = {{NULL}, {NULL}};
    WorkerPool workers;
    int concurrent = workload->action_count != 0;
    if (concurrent)
        workers_start(&workers, &workload->shared);

    int head = 0, arrived = 0, completed = 0, success = 0;
    int64_t time = 0;
    while (completed < n) {
        /* Final-resource operations at a completion offset must finish before
         * memory is freed. In resource-free runs this is exactly the A2 order. */
        Process *jobs[DOCTORS];
        int count = 0;
        for (int d = 0; d < DOCTORS; d++)
            if (doctors[d].patient != NULL && action_due(doctors[d].patient))
                jobs[count++] = doctors[d].patient;
        if (count != 0 && !apply_batch(&workers, jobs, count, doctors, &ready, time))
            goto cleanup;

        for (int i = 0; i < n; i++) {
            Process *p = &workload->patients[i];
            if (p->state == RUNNING && p->remaining == 0 &&
                p->action_next == p->action_count) {
                assert(p->held == 0 && p->reserved == 0);
                doctors[p->doctor].patient = NULL;
                p->doctor = -1;
                p->state = TERMINATED;
                p->completion = time;
                memory_release(memory, p);
                resource_trace(&workload->shared, time, p, "COMPLETE", "SPACE");
                completed++;
            }
        }

        while (arrived < n && arrival_order[arrived]->arrival <= time) {
            arrival_order[arrived]->state = BLOCKED_MEMORY;
            arrived++;
        }
        while (head < arrived) {
            Process *p = arrival_order[head];
            /* Deliberately do not scan smaller later requests: that would
             * improve packing but violate the required head-of-line policy. */
            if (!memory_allocate(memory, p, allocator))
                break; /* Strict FIFO: a smaller later request may not bypass. */
            p->mem_admit = time;
            p->state = READY;
            ready.items[ready.count++] = p;
            char location[32];
            snprintf(location, sizeof(location), "SPACE@%d+%d", p->space_start, p->space_req);
            resource_trace(&workload->shared, time, p, "MEM_ADMIT", location);
            head++;
        }

        if (concurrent) {
            /* A release changes the generation. Retry via the synchronized job
             * queue, never polling a running worker or consuming virtual work. */
            do {
                count = 0;
                for (int i = 0; i < n && count < DOCTORS; i++) {
                    Process *p = &workload->patients[i];
                    if (p->state == BLOCKED_RESOURCE &&
                        p->blocked_generation < workload->shared.generation)
                        jobs[count++] = p;
                }
                if (count != 0 && !apply_batch(&workers, jobs, count, doctors, &ready, time))
                    goto cleanup;
            } while (count != 0);
        }

        /* Reuse A1 selection/preemption rather than introducing a second
         * scheduler. Memory admission is the gate into its existing ready set. */
        schedule(&ready, doctors, scheduler, time);
        if (completed == n)
            break;
        int immediate = 0;
        for (int d = 0; d < DOCTORS; d++) {
            Process *p = doctors[d].patient;
            if (p != NULL && (p->remaining == 0 || action_due(p)))
                immediate = 1;
        }
        if (immediate)
            continue;

        /* Resource offsets measure completed patient work, not wall time.
         * A preemption or resource wait therefore postpones an offset naturally.
         * Jumping to the next arrival/action/completion avoids per-tick polling. */
        int64_t next = arrived < n ? arrival_order[arrived]->arrival : INT64_MAX;
        for (int d = 0; d < DOCTORS; d++) {
            Process *p = doctors[d].patient;
            if (p == NULL)
                continue;
            int64_t delta = p->remaining;
            if (p->action_next < p->action_count)
                delta = p->actions[p->action_next].offset - (p->service - p->remaining);
            if (time + delta < next)
                next = time + delta;
        }
        if (next == INT64_MAX || next <= time) {
            fprintf(stderr, "Unsatisfiable request or unresolved deadlock at time %" PRId64 "\n", time);
            goto cleanup;
        }
        int64_t elapsed = next - time;
        memory->occupied_time += (long double)memory->occupied * elapsed;
        for (int d = 0; d < DOCTORS; d++)
            if (doctors[d].patient != NULL)
                doctors[d].patient->remaining -= elapsed;
        time = next;
    }
    assert(memory->occupied == 0);
    for (int r = 0; r < workload->shared.count; r++)
        assert(workload->shared.resources[r].owner == NULL);
    success = 1;

cleanup:
    if (concurrent)
        workers_stop(&workers);
    free(arrival_order);
    free(ready.items);
    return success;
}

void report_integrated(FILE *output, const Workload *workload,
                       const MemoryPool *memory, int final_mode)
{
    long double waiting = 0, turnaround = 0, response = 0, memory_wait = 0, busy = 0;
    int64_t first = INT64_MAX, last = 0;
    int blocked = 0;
    for (int i = 0; i < workload->count; i++) {
        const Process *p = &workload->patients[i];
        int64_t tat = p->completion - p->arrival;
        int64_t wt = tat - p->service;
        int64_t rt = p->start - p->arrival;
        int64_t mw = p->mem_admit - p->arrival;
        int64_t rw = wt - mw - p->resource_wait;
        assert(mw >= 0 && rw >= 0 && p->resource_wait >= 0);
        fprintf(output, "PROCESS,%s,%d,%d,%d,%" PRId64 ",%" PRId64
                ",%" PRId64 ",%" PRId64 ",%" PRId64 ",%" PRId64
                ",%" PRId64 ",%" PRId64,
                p->id, p->arrival, p->priority, p->service, p->start,
                p->completion, wt, tat, rt, p->mem_admit, mw, rw);
        if (final_mode)
            fprintf(output, ",%" PRId64, p->resource_wait);
        fputc('\n', output);
        waiting += wt;
        turnaround += tat;
        response += rt;
        memory_wait += mw;
        busy += p->service;
        blocked += mw > 0;
        if (p->arrival < first)
            first = p->arrival;
        if (p->completion > last)
            last = p->completion;
    }
    long double elapsed = last - first;
    fprintf(output, "SUMMARY,AVERAGE_WAITING,%.6Lf\n", waiting / workload->count);
    fprintf(output, "SUMMARY,AVERAGE_TURNAROUND,%.6Lf\n", turnaround / workload->count);
    fprintf(output, "SUMMARY,AVERAGE_RESPONSE,%.6Lf\n", response / workload->count);
    fprintf(output, "SUMMARY,THROUGHPUT,%.15Lf\n", workload->count / elapsed);
    fprintf(output, "SUMMARY,SERVICE_UTILIZATION_PCT,%.6Lf\n", 100 * busy / (2 * elapsed));
    fprintf(output, "SUMMARY,AVERAGE_MEMORY_WAIT,%.6Lf\n", memory_wait / workload->count);
    fprintf(output, "SUMMARY,COMPLETED_COUNT,%d\n", workload->count);
    fprintf(output, "SUMMARY,BLOCKED_FOR_MEMORY_COUNT,%d\n", blocked);
    fprintf(output, "POOL,SPACE,6,%d,%.6Lf,%d\n", memory->peak,
            100 * memory->occupied_time / (SPACE_CAPACITY * elapsed), memory->max_fragmentation);
    if (final_mode) {
        /* Resource IDs are independent of their internal declaration indices. */
        for (int r = 0; r < workload->shared.count; r++) {
            const SharedResource *chosen = NULL;
            for (int i = 0; i < workload->shared.count; i++) {
                const SharedResource *candidate = &workload->shared.resources[i];
                int rank = 0;
                for (int j = 0; j < workload->shared.count; j++)
                    rank += strcmp(workload->shared.resources[j].id, candidate->id) < 0;
                if (rank == r)
                    chosen = candidate;
            }
            assert(chosen != NULL);
            fprintf(output, "RESOURCE,%s,1,%d,%d,%d\n", chosen->id,
                    chosen->max_holders, chosen->acquisitions, chosen->wait_events);
        }
        fprintf(output, "CHECK,EXCLUSIVITY_VIOLATIONS,%d\n", workload->shared.violations);
        fprintf(output, "CHECK,UNRESOLVED_DEADLOCKS,0\n");
        fprintf(output, "CHECK,COMPLETED_COUNT,%d\n", workload->count);
    }
}

static int same_file(const char *a, const char *b)
{
    struct stat left, right;
    return a != NULL && b != NULL && strcmp(a, "-") != 0 && strcmp(b, "-") != 0 &&
        (strcmp(a, b) == 0 || (stat(a, &left) == 0 && stat(b, &right) == 0 &&
         left.st_dev == right.st_dev && left.st_ino == right.st_ino));
}

int integrated_main(int argc, char *argv[])
{
    Algorithm scheduler;
    Allocator allocator;
    if (strcmp(argv[2], "FCFS") == 0)
        scheduler = FCFS;
    else if (strcmp(argv[2], "PRIORITY") == 0)
        scheduler = PRIORITY;
    else if (strcmp(argv[2], "PRIORITY_PREEMPTIVE") == 0)
        scheduler = PRIORITY_PREEMPTIVE;
    else {
        fprintf(stderr, "Unknown Hospital scheduler\n");
        return EXIT_FAILURE;
    }
    if (strcmp(argv[3], "FIRST_FIT") == 0)
        allocator = FIRST_FIT;
    else if (strcmp(argv[3], "BEST_FIT") == 0)
        allocator = BEST_FIT;
    else if (strcmp(argv[3], "WORST_FIT") == 0)
        allocator = WORST_FIT;
    else {
        fprintf(stderr, "Unknown allocator: use FIRST_FIT, BEST_FIT, or WORST_FIT\n");
        return EXIT_FAILURE;
    }
    const char *destination = NULL, *trace_path = NULL;
    int final_mode = 0;
#ifdef FINAL_DEFAULT
    final_mode = 1;
#endif
    for (int i = 4; i < argc; i++) {
        if (strcmp(argv[i], "--final") == 0)
            final_mode = 1;
        else if (strcmp(argv[i], "--trace") == 0 && i + 1 < argc && trace_path == NULL &&
                 (argv[i + 1][0] != '-' || strcmp(argv[i + 1], "-") == 0))
            trace_path = argv[++i];
        else if (destination == NULL && (argv[i][0] != '-' || strcmp(argv[i], "-") == 0))
            destination = argv[i];
        else {
            fprintf(stderr, "Usage: %s INPUT SCHEDULER ALLOCATOR [OUTPUT|-] [--final] [--trace FILE|-]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }
#ifdef A2_ONLY
    if (final_mode) {
        fprintf(stderr, "Use hospital-final for final-project output\n");
        return EXIT_FAILURE;
    }
#endif
    if (same_file(argv[1], destination) || same_file(argv[1], trace_path) ||
        same_file(destination, trace_path)) {
        fprintf(stderr, "Input, output, and trace must be distinct files\n");
        return EXIT_FAILURE;
    }
    Workload workload = {0};
    if (!load_workload(argv[1], &workload))
        return EXIT_FAILURE;
    final_mode |= workload.has_resource_section;
    if (trace_path != NULL) {
        workload.shared.trace = strcmp(trace_path, "-") == 0 ? stderr : fopen(trace_path, "w");
        if (workload.shared.trace == NULL) {
            perror("Could not open trace output");
            free_processes(workload.patients, workload.count);
            return EXIT_FAILURE;
        }
    }
    MemoryPool memory = {0};
    int success = run_integrated(&workload, scheduler, allocator, &memory);
    if (workload.shared.trace != NULL && workload.shared.trace != stderr &&
        fclose(workload.shared.trace) != 0) {
        perror("Could not close resource trace");
        success = 0;
    }
    if (success) {
        int owns_output = destination != NULL && strcmp(destination, "-") != 0;
        FILE *output = owns_output ? fopen(destination, "w") : stdout;
        if (output == NULL) {
            perror("Could not open result output");
            success = 0;
        } else {
            report_integrated(output, &workload, &memory, final_mode);
            success = fflush(output) == 0 && !ferror(output);
            if (owns_output && fclose(output) != 0)
                success = 0;
            if (!success)
                fprintf(stderr, "Could not write complete results\n");
        }
    }
    free_processes(workload.patients, workload.count);
    return success ? EXIT_SUCCESS : EXIT_FAILURE;
}
