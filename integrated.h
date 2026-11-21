#ifndef INTEGRATED_H
#define INTEGRATED_H
#include "memory.h"
#include "resources.h"

typedef struct {
    Process *patients;
    int count;
    int has_resource_section;
    int action_count;
    ResourceSystem shared;
} Workload;

int load_workload(const char *filename, Workload *workload);
int run_integrated(Workload *workload, Algorithm scheduler, Allocator allocator,
                   MemoryPool *memory);
void report_integrated(FILE *output, const Workload *workload,
                       const MemoryPool *memory, int final_mode);
#endif
