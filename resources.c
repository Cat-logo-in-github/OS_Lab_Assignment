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

/* Reserve an entire acquisition episode before granting its first acquire.
 * The parser computes its resource union up to the next empty logical held set.
 * Reservations survive early logical releases until that episode ends. Thus a
 * process never waits for another resource while holding a partial bundle.
 * This accepts reversed input orders without rejecting otherwise valid jobs.
 * Trade-off: a reserved-but-not-yet-used or early-released resource is withheld
 * until the episode ends. Conservative reservation sacrifices utilization to
 * remove hold-and-wait; it is not an optimal-throughput or FIFO-fair lock. */
static int execute_actions(ResourceSystem *system, Process *patient, int64_t time)
{
    checked(pthread_mutex_lock(&system->mutex));
    while (patient->action_next < patient->action_count) {
        ResourceAction *action = &patient->actions[patient->action_next];
        if (action->offset != patient->service - patient->remaining)
            break;
        unsigned bit = 1u << action->resource;
        SharedResource *resource = &system->resources[action->resource];
        if (action->acquire) {
            if (patient->reserved == 0) {
                for (int r = 0; r < system->count; r++) {
                    if ((action->bundle & (1u << r)) != 0 &&
                        system->resources[r].owner != NULL) {
                        system->resources[r].wait_events++;
                        patient->blocked_generation = system->generation;
                        resource_trace(system, time, patient, "BLOCK",
                                       system->resources[r].id);
                        checked(pthread_mutex_unlock(&system->mutex));
                        return 1;
                    }
                }
                patient->reserved = action->bundle;
                for (int r = 0; r < system->count; r++) {
                    if ((patient->reserved & (1u << r)) != 0) {
                        system->resources[r].owner = patient;
                        system->resources[r].max_holders = 1;
                        resource_trace(system, time, patient, "RESERVE",
                                       system->resources[r].id);
                    }
                }
            }
            if (resource->owner != patient || (patient->held & bit) != 0) {
                system->violations++;
                checked(pthread_mutex_unlock(&system->mutex));
                return -1;
            }
            patient->held |= bit;
            resource->acquisitions++;
            resource_trace(system, time, patient, "ACQUIRE", resource->id);
        } else {
            if (resource->owner != patient || (patient->held & bit) == 0) {
                system->violations++;
                checked(pthread_mutex_unlock(&system->mutex));
                return -1;
            }
            patient->held &= ~bit;
            resource_trace(system, time, patient, "RELEASE", resource->id);
            if (patient->held == 0) {
                for (int r = 0; r < system->count; r++) {
                    if ((patient->reserved & (1u << r)) != 0) {
                        system->resources[r].owner = NULL;
                        resource_trace(system, time, patient, "UNRESERVE",
                                       system->resources[r].id);
                    }
                }
                patient->reserved = 0;
                system->generation++;
            }
        }
        patient->action_next++;
    }
    checked(pthread_mutex_unlock(&system->mutex));
    return 0;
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
