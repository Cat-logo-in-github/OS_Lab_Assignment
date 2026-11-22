#ifndef HOSPITAL_H
#define HOSPITAL_H
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>
#define DOCTORS 2

typedef enum {
    NEW,
    READY,
    RUNNING,
    TERMINATED,
    BLOCKED_MEMORY,
    BLOCKED_RESOURCE
} ProcessState;

typedef enum {
    FCFS,
    PRIORITY,
    PRIORITY_PREEMPTIVE
} Algorithm;

typedef struct {
    int offset;
    int acquire;
    int resource;
    unsigned bundle;
} ResourceAction;

typedef struct Process {
    char *id;
    int arrival;
    int priority;
    int service;
    char *category;

    ProcessState state;
    int doctor;              /* -1 if not assigned */
    int64_t remaining;
    int64_t start;           /* First start; -1 until scheduled. */
    int64_t completion;

    /* One patient record is shared by scheduling and admission. Ready/doctor
     * structures hold pointers rather than copies, so preemption cannot lose
     * progress or accidentally create a second owner of the same bed slots. */
    int space_req;
    int space_start;
    int64_t mem_admit;
    int64_t resource_wait;
    int64_t blocked_since;
    ResourceAction *actions;
    int action_count;
    int action_capacity;
    int action_next;
    unsigned long blocked_generation;
    unsigned held;
    unsigned reserved;
    int memory_bypasses;
    int64_t ready_since;
    int64_t ready_credit;
    uint64_t ready_ticket;
    int effective_priority;
    unsigned waiting_mask;
    unsigned episode_bundle;
    unsigned recovery_bundle;
    unsigned recovery_held;
    int using_bundle;
    struct Process *wait_next;
    int queued;
} Process;

typedef struct {
    Process **items;
    int count;
} ReadySet;

typedef struct {
    Process *patient;
} DoctorSlot;

char *trim(char *text);
int parse_integer(const char *text, int minimum, int *value);
int read_line(FILE *fp, char **line, size_t *capacity);
void free_processes(Process processes[], int n);
int compare_id(const Process *a, const Process *b);
int fcfs_better(const Process *a, const Process *b);
int result_id_compare(const void *left, const void *right);
Process *ready_remove(ReadySet *ready, int index);
void start_process(Process *p, DoctorSlot doctors[DOCTORS], int doctor, int64_t time);
void schedule(ReadySet *ready, DoctorSlot doctors[DOCTORS], Algorithm algorithm,
              int64_t time);
int integrated_main(int argc, char *argv[]);
int deadlock_demo(void);
#endif
