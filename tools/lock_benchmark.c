#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define WORKERS 4
typedef struct {
    pthread_mutex_t global;
    pthread_mutex_t individual[WORKERS];
    pthread_mutex_t gate;
    pthread_cond_t condition;
    int arrived;
    int started;
    int fine;
    int contended;
    int iterations;
    uint64_t counters[WORKERS];
} Benchmark;
typedef struct { Benchmark *benchmark; int index; } Argument;

static void check(int error)
{
    if (error) { fprintf(stderr,"pthread: %s\n",strerror(error)); exit(EXIT_FAILURE); }
}

static uint64_t nanoseconds(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC,&now) != 0) { perror("clock_gettime"); exit(EXIT_FAILURE); }
    return (uint64_t)now.tv_sec*UINT64_C(1000000000)+(uint64_t)now.tv_nsec;
}

static void *worker(void *value)
{
    Argument *argument = value;
    Benchmark *b = argument->benchmark;
    int resource = b->contended ? 0 : argument->index;
    pthread_mutex_t *lock = b->fine ? &b->individual[resource] : &b->global;
    check(pthread_mutex_lock(&b->gate));
    b->arrived++;
    check(pthread_cond_broadcast(&b->condition));
    while (!b->started) check(pthread_cond_wait(&b->condition,&b->gate));
    check(pthread_mutex_unlock(&b->gate));
    for (int i = 0; i < b->iterations; i++) {
        check(pthread_mutex_lock(lock));
        b->counters[resource]++;
        check(pthread_mutex_unlock(lock));
    }
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc != 4 || (strcmp(argv[1],"global") && strcmp(argv[1],"per_resource")) ||
        (strcmp(argv[2],"shared") && strcmp(argv[2],"independent"))) {
        fprintf(stderr,"Usage: lock-benchmark global|per_resource shared|independent ITERATIONS\n");
        return EXIT_FAILURE;
    }
    char *end;
    errno = 0;
    long count = strtol(argv[3],&end,10);
    if (errno || end == argv[3] || *end || count < 1 || count > 10000000) return EXIT_FAILURE;
    Benchmark b = {.fine = strcmp(argv[1],"per_resource") == 0,
                   .contended = strcmp(argv[2],"shared") == 0, .iterations = (int)count};
    check(pthread_mutex_init(&b.global,NULL));
    check(pthread_mutex_init(&b.gate,NULL));
    check(pthread_cond_init(&b.condition,NULL));
    pthread_t threads[WORKERS];
    Argument arguments[WORKERS];
    for (int i = 0; i < WORKERS; i++) check(pthread_mutex_init(&b.individual[i],NULL));
    for (int i = 0; i < WORKERS; i++) {
        arguments[i] = (Argument){&b,i};
        check(pthread_create(&threads[i],NULL,worker,&arguments[i]));
    }
    check(pthread_mutex_lock(&b.gate));
    while (b.arrived < WORKERS) check(pthread_cond_wait(&b.condition,&b.gate));
    /* Measure real elapsed time after creation and rendezvous. This benchmark
     * compares metadata locks, not virtual scheduling or simulated service. */
    uint64_t start = nanoseconds();
    b.started = 1;
    check(pthread_cond_broadcast(&b.condition));
    check(pthread_mutex_unlock(&b.gate));
    for (int i = 0; i < WORKERS; i++) check(pthread_join(threads[i],NULL));
    uint64_t elapsed = nanoseconds()-start, total = 0;
    for (int i = 0; i < WORKERS; i++) total += b.counters[i];
    if (total != (uint64_t)WORKERS*(uint64_t)count) return EXIT_FAILURE;
    printf("{\"strategy\":\"%s\",\"workload\":\"%s\",\"workers\":%d,\"operations\":%" PRIu64
           ",\"elapsed_ns\":%" PRIu64 ",\"ns_per_operation\":%.3f}\n",
           argv[1],argv[2],WORKERS,total,elapsed,(double)elapsed/total);
    for (int i = 0; i < WORKERS; i++) check(pthread_mutex_destroy(&b.individual[i]));
    check(pthread_cond_destroy(&b.condition));
    check(pthread_mutex_destroy(&b.gate));
    check(pthread_mutex_destroy(&b.global));
    return EXIT_SUCCESS;
}
