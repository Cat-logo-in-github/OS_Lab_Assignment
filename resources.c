#include "resources.h"
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static void checked(int error)
{
    if (error != 0) {
        fprintf(stderr, "Thread synchronization failed: %s\n", strerror(error));
        exit(EXIT_FAILURE);
    }
}

const char *hospital_resource_name(const char *name)
{
    static const char *names[] = {
        "XRAY", "MRI", "NURSE_1", "NURSE_2", "NURSE_3", "ROOM_1", "ROOM_2"
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (strcmp(names[i], name) == 0)
            return names[i];
    return NULL;
}

void resource_trace(ResourceSystem *system, int64_t time, const Process *patient,
                    const char *event, const char *resource)
{
    if (system->trace != NULL)
        fprintf(system->trace,
                "EVENT,%" PRId64 ",THREAD,%lu,PROCESS,%s,%s,RESOURCE,%s\n",
                time, (unsigned long)pthread_self(), patient->id, event, resource);
}

/* Resource metadata stays under one mutex in every policy. Experiments may
 * change admission/prevention, never the atomic check-and-assign invariant. */
static int blocked(ResourceSystem *s, Process *p, unsigned mask, int resource, int64_t time)
{
    p->waiting_mask = mask;
    p->blocked_generation = s->generation;
    s->resources[resource].wait_events++;
    resource_trace(s,time,p,"BLOCK",s->resources[resource].id);
    return 1;
}

static int conflict(ResourceSystem *s, Process *p, unsigned mask)
{
    for (int r = 0; r < s->count; r++)
        if ((mask & (1u << r)) && s->resources[r].owner != NULL &&
            s->resources[r].owner != p)
            return r;
    return -1;
}

static void reserve(ResourceSystem *s, Process *p, unsigned mask, int64_t time)
{
    p->reserved |= mask;
    for (int r = 0; r < s->count; r++) {
        if (!(mask & (1u << r))) continue;
        s->resources[r].owner = p;
        s->resources[r].max_holders = 1;
        resource_trace(s,time,p,"RESERVE",s->resources[r].id);
    }
}

static void unreserve(ResourceSystem *s, Process *p, unsigned mask, int64_t time)
{
    for (int r = 0; r < s->count; r++) {
        if (!(mask & (1u << r))) continue;
        s->resources[r].owner = NULL;
        resource_trace(s,time,p,"UNRESERVE",s->resources[r].id);
    }
    p->reserved &= ~mask;
    s->generation++;
}

static void enqueue(ResourceSystem *s, Process *p, int64_t time)
{
    if (!s->fifo || p->queued) return;
    p->queued = 1;
    p->wait_next = NULL;
    if (s->wait_tail) s->wait_tail->wait_next = p;
    else s->wait_head = p;
    s->wait_tail = p;
    resource_trace(s,time,p,"QUEUE", "-");
}

static int execute_actions(ResourceSystem *system, Process *patient, int64_t time)
{
    checked(pthread_mutex_lock(&system->mutex));
    int result = 0;
    if (patient->recovery_bundle) {
        int r = conflict(system,patient,patient->recovery_bundle);
        if (r >= 0) {
            result = blocked(system,patient,patient->recovery_bundle,r,time);
            goto done;
        }
        reserve(system,patient,patient->recovery_bundle,time);
        /* Restore logical ownership, not executed service or input action count.
         * No work is replayed, so the original waiting-time identity still holds. */
        patient->held = patient->recovery_held;
        patient->using_bundle = 1;
        patient->recovery_bundle = patient->recovery_held = 0;
        patient->waiting_mask = 0;
        resource_trace(system,time,patient,"RESTORE", "-");
    }
    while (patient->action_next < patient->action_count) {
        ResourceAction *action = &patient->actions[patient->action_next];
        if (action->offset != patient->service-patient->remaining) break;
        unsigned bit = 1u << action->resource;
        SharedResource *resource = &system->resources[action->resource];
        if (action->acquire) {
            if (patient->held == 0 && patient->reserved == 0)
                patient->episode_bundle = action->bundle;
            if (patient->reserved == 0 || (system->recovery && !patient->using_bundle)) {
                unsigned requested = system->recovery && !patient->using_bundle ? bit : patient->episode_bundle;
                enqueue(system,patient,time);
                int r = conflict(system,patient,requested);
                if (r >= 0 || (system->fifo && system->wait_head != patient)) {
                    result = blocked(system,patient,requested,r >= 0 ? r : action->resource,time);
                    goto done;
                }
                reserve(system,patient,requested,time);
                patient->using_bundle = !system->recovery;
                if (system->fifo) {
                    system->wait_head = patient->wait_next;
                    if (!system->wait_head) system->wait_tail = NULL;
                    patient->queued = 0;
                    patient->wait_next = NULL;
                    /* A new queue head may use a different, already free bundle. */
                    system->generation++;
                    resource_trace(system,time,patient,"QUEUE_GRANT", "-");
                }
            }
            if (resource->owner != patient || (patient->held & bit)) {
                system->violations++;
                result = -1;
                goto done;
            }
            patient->held |= bit;
            patient->waiting_mask = 0;
            resource->acquisitions++;
            resource_trace(system,time,patient,"ACQUIRE",resource->id);
        } else {
            if (resource->owner != patient || !(patient->held & bit)) {
                system->violations++;
                result = -1;
                goto done;
            }
            patient->held &= ~bit;
            resource_trace(system,time,patient,"RELEASE",resource->id);
            if (!patient->using_bundle)
                unreserve(system,patient,bit,time);
            else if (patient->held == 0)
                unreserve(system,patient,patient->reserved,time);
            if (patient->held == 0) {
                patient->episode_bundle = 0;
                patient->using_bundle = 0;
            }
        }
        patient->action_next++;
    }
done:
    checked(pthread_mutex_unlock(&system->mutex));
    return result;
}

/* DFS over actual pending requests and owners, not a precomputed demo cycle. */
typedef struct {
    ResourceSystem *system;
    Process *patients;
    int *color;
    int *stack;
    int depth;
    Process *victim;
} CycleSearch;

static int find_cycle(CycleSearch *search, int index)
{
    Process *p = &search->patients[index];
    search->color[index] = 1;
    search->stack[search->depth++] = index;
    for (int r = 0; r < search->system->count; r++) {
        Process *owner = search->system->resources[r].owner;
        if (!(p->waiting_mask & (1u << r)) || owner == NULL || owner == p ||
            owner->state != BLOCKED_RESOURCE) continue;
        int next = (int)(owner-search->patients);
        if (search->color[next] == 1) {
            int begin = 0;
            while (search->stack[begin] != next) begin++;
            search->victim = owner;
            for (int i = begin; i < search->depth; i++) {
                Process *candidate = &search->patients[search->stack[i]];
                if (strcmp(candidate->id,search->victim->id) > 0)
                    search->victim = candidate;
            }
            return 1;
        }
        if (!search->color[next] && find_cycle(search,next)) return 1;
    }
    search->depth--;
    search->color[index] = 2;
    return 0;
}

int resources_recover_cycle(ResourceSystem *s, Process *patients, int count, int64_t time)
{
    if (!s->recovery) return 0;
    int *color = calloc((size_t)count,sizeof(*color));
    int *stack = calloc((size_t)count,sizeof(*stack));
    if (color == NULL || stack == NULL) {
        free(color); free(stack);
        fprintf(stderr,"Out of memory during cycle detection\n");
        return -1;
    }
    checked(pthread_mutex_lock(&s->mutex));
    CycleSearch search = {s,patients,color,stack,0,NULL};
    for (int i = 0; i < count && search.victim == NULL; i++)
        if (patients[i].state == BLOCKED_RESOURCE && !color[i])
            find_cycle(&search,i);
    if (search.victim != NULL) {
        Process *victim = search.victim;
        s->detected_cycles++;
        s->recoveries++;
        resource_trace(s,time,victim,"CYCLE_VICTIM", "-");
        victim->recovery_held = victim->held;
        victim->recovery_bundle = victim->episode_bundle;
        victim->held = 0;
        unreserve(s,victim,victim->reserved,time);
        victim->waiting_mask = victim->recovery_bundle;
        resource_trace(s,time,victim,"ROLLBACK", "-");
    }
    checked(pthread_mutex_unlock(&s->mutex));
    free(color); free(stack);
    return search.victim != NULL;
}

static void *worker_main(void *argument)
{
    /* A failed acquire returns a BLOCK result instead of parking this worker
     * while it owns a doctor job. Otherwise two blocked workers could prevent
     * a ready holder from executing the release needed to wake them. */
    WorkerArgument *worker = argument;
    WorkerPool *pool = worker->pool;
    unsigned long seen = 0;
    checked(pthread_mutex_lock(&pool->mutex));
    for (;;) {
        while (!pool->stop &&
               (pool->generation == seen || worker->index >= pool->count))
            checked(pthread_cond_wait(&pool->condition, &pool->mutex));
        if (pool->stop)
            break;
        seen = pool->generation;
        Process *patient = pool->jobs[worker->index];
        int64_t time = pool->time;
        resource_trace(pool->system, time, patient, "WORKER_READY", "-");
        pool->arrived++;
        checked(pthread_cond_broadcast(&pool->condition));
        /* Both workers enter the batch before either mutates resources. This
         * demonstrates overlapping real activity without timing-based sleeps. */
        while (pool->arrived < pool->count)
            checked(pthread_cond_wait(&pool->condition, &pool->mutex));
        checked(pthread_mutex_unlock(&pool->mutex));

        int result = execute_actions(pool->system, patient, time);

        checked(pthread_mutex_lock(&pool->mutex));
        pool->results[worker->index] = result;
        pool->done++;
        checked(pthread_cond_broadcast(&pool->condition));
    }
    checked(pthread_mutex_unlock(&pool->mutex));
    return NULL;
}

void workers_start(WorkerPool *pool, ResourceSystem *system)
{
    memset(pool, 0, sizeof(*pool));
    pool->system = system;
    checked(pthread_mutex_init(&system->mutex, NULL));
    checked(pthread_mutex_init(&pool->mutex, NULL));
    checked(pthread_cond_init(&pool->condition, NULL));
    for (int i = 0; i < DOCTORS; i++) {
        pool->arguments[i] = (WorkerArgument){pool, i};
        checked(pthread_create(&pool->threads[i], NULL, worker_main,
                               &pool->arguments[i]));
    }
}

void workers_batch(WorkerPool *pool, Process **jobs, int count, int64_t time)
{
    checked(pthread_mutex_lock(&pool->mutex));
    pool->count = count;
    pool->arrived = 0;
    pool->done = 0;
    pool->time = time;
    for (int i = 0; i < count; i++)
        pool->jobs[i] = jobs[i];
    pool->generation++;
    checked(pthread_cond_broadcast(&pool->condition));
    while (pool->done < count)
        checked(pthread_cond_wait(&pool->condition, &pool->mutex));
    checked(pthread_mutex_unlock(&pool->mutex));
}

void workers_stop(WorkerPool *pool)
{
    checked(pthread_mutex_lock(&pool->mutex));
    pool->stop = 1;
    checked(pthread_cond_broadcast(&pool->condition));
    checked(pthread_mutex_unlock(&pool->mutex));
    for (int i = 0; i < DOCTORS; i++)
        checked(pthread_join(pool->threads[i], NULL));
    checked(pthread_cond_destroy(&pool->condition));
    checked(pthread_mutex_destroy(&pool->mutex));
    checked(pthread_mutex_destroy(&pool->system->mutex));
}

typedef struct {
    pthread_mutex_t resources[2];
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    int arrived;
    int attempted;
    int failed;
} UnsafeDemo;
typedef struct { UnsafeDemo *demo; int index; } DemoArgument;

static void *unsafe_worker(void *argument)
{
    /* Two barriers force both first locks and both conflicting attempts to
     * overlap. trylock demonstrates the wait-for cycle without ever blocking
     * on the second lock; a second rendezvous prevents an early unlock from
     * hiding the cycle. No sleeps or timeout guesses establish correctness. */
    DemoArgument *worker = argument;
    UnsafeDemo *demo = worker->demo;
    int first = worker->index, second = 1 - first;
    checked(pthread_mutex_lock(&demo->resources[first]));
    checked(pthread_mutex_lock(&demo->mutex));
    printf("UNSAFE,P%d,HOLDS,%s,REQUESTS,%s\n", first + 1,
           first == 0 ? "XRAY" : "MRI", second == 0 ? "XRAY" : "MRI");
    demo->arrived++;
    checked(pthread_cond_broadcast(&demo->condition));
    while (demo->arrived < 2)
        checked(pthread_cond_wait(&demo->condition, &demo->mutex));
    checked(pthread_mutex_unlock(&demo->mutex));

    int error = pthread_mutex_trylock(&demo->resources[second]);
    if (error == 0)
        checked(pthread_mutex_unlock(&demo->resources[second]));
    else if (error != EBUSY)
        checked(error);

    checked(pthread_mutex_lock(&demo->mutex));
    demo->failed += error == EBUSY;
    demo->attempted++;
    checked(pthread_cond_broadcast(&demo->condition));
    while (demo->attempted < 2)
        checked(pthread_cond_wait(&demo->condition, &demo->mutex));
    checked(pthread_mutex_unlock(&demo->mutex));
    checked(pthread_mutex_unlock(&demo->resources[first]));
    return NULL;
}

int deadlock_demo(void)
{
    UnsafeDemo demo = {0};
    pthread_t threads[2];
    DemoArgument arguments[2];
    checked(pthread_mutex_init(&demo.mutex, NULL));
    checked(pthread_cond_init(&demo.condition, NULL));
    for (int i = 0; i < 2; i++)
        checked(pthread_mutex_init(&demo.resources[i], NULL));
    for (int i = 0; i < 2; i++) {
        arguments[i] = (DemoArgument){&demo, i};
        checked(pthread_create(&threads[i], NULL, unsafe_worker, &arguments[i]));
    }
    for (int i = 0; i < 2; i++)
        checked(pthread_join(threads[i], NULL));
    printf("UNSAFE,WAIT_FOR_CYCLE,%s\n", demo.failed == 2 ? "P1->P2->P1" : "NONE");
    printf("UNSAFE,BOUNDED_EXIT,RESOURCES_RELEASED\n");
    printf("PREVENTION,ATOMIC_BUNDLE_RESERVATION,BREAKS_HOLD_AND_WAIT\n");
    for (int i = 0; i < 2; i++)
        checked(pthread_mutex_destroy(&demo.resources[i]));
    checked(pthread_cond_destroy(&demo.condition));
    checked(pthread_mutex_destroy(&demo.mutex));
    return demo.failed == 2 ? EXIT_SUCCESS : EXIT_FAILURE;
}
