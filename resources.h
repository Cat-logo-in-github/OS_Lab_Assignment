#ifndef RESOURCES_H
#define RESOURCES_H
#include "hospital.h"
#include <pthread.h>

#define MAX_RESOURCES 7
typedef struct {
    const char *id;
    Process *owner;
    int acquisitions;
    int wait_events;
    int max_holders;
} SharedResource;

typedef struct {
    SharedResource resources[MAX_RESOURCES];
    int count;
    unsigned long generation;
    int violations;
    FILE *trace;
    pthread_mutex_t mutex;
    int fifo;
    int recovery;
    Process *wait_head;
    Process *wait_tail;
    int detected_cycles;
    int recoveries;
} ResourceSystem;

typedef struct WorkerPool WorkerPool;
typedef struct { WorkerPool *pool; int index; } WorkerArgument;
struct WorkerPool {
    ResourceSystem *system;
    pthread_t threads[DOCTORS];
    WorkerArgument arguments[DOCTORS];
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    Process *jobs[DOCTORS];
    int results[DOCTORS];
    int count;
    int arrived;
    int done;
    int stop;
    unsigned long generation;
    int64_t time;
};

const char *hospital_resource_name(const char *name);
void workers_start(WorkerPool *pool, ResourceSystem *system);
void workers_batch(WorkerPool *pool, Process **jobs, int count, int64_t time);
void workers_stop(WorkerPool *pool);
void resource_trace(ResourceSystem *system, int64_t time, const Process *patient,
                    const char *event, const char *resource);
int resources_recover_cycle(ResourceSystem *system, Process *patients, int count,
                            int64_t time);
#endif
