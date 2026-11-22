#ifndef INTEGRATED_H
#define INTEGRATED_H
#include "memory.h"
#include "resources.h"

typedef enum { ADMIT_FIFO, ADMIT_BYPASS, ADMIT_PRIORITY } Admission;
typedef struct {
    int enabled;
    int capacity;
    int compact;
    Admission admission;
    int max_bypass;
    int aging;
    uint64_t seed;
    FILE *snapshots;
    uint64_t frames;
    uint64_t ready_sequence;
} Experiment;

typedef struct {
    Process *patients;
    int count;
    int has_resource_section;
    int action_count;
    ResourceSystem shared;
    Experiment experiment;
} Workload;

int load_workload(const char *filename, Workload *workload);
int run_integrated(Workload *workload, Algorithm scheduler, Allocator allocator,
                   MemoryPool *memory);
void report_integrated(FILE *output, const Workload *workload,
                       const MemoryPool *memory, int final_mode);
void experiment_ready(Workload *workload, Process *patient, int64_t time);
void experiment_schedule(Workload *workload, ReadySet *ready,
                         DoctorSlot doctors[DOCTORS], Algorithm scheduler, int64_t time);
int64_t experiment_next_aging(const Workload *workload, int64_t time);
void experiment_snapshot(Workload *workload, const MemoryPool *memory,
                         const DoctorSlot doctors[DOCTORS], int64_t time);
void experiment_stats(FILE *output, const Workload *workload, const MemoryPool *memory);
#endif
