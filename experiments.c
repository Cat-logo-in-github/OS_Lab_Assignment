#include "integrated.h"
#include <inttypes.h>
#include <limits.h>
#include <string.h>

void experiment_ready(Workload *workload, Process *p, int64_t time)
{
    p->state = READY;
    p->ready_since = time;
    p->ready_ticket = ++workload->experiment.ready_sequence;
}

static int effective(const Workload *w, const Process *p, int64_t time)
{
    if (!w->experiment.aging)
        return p->priority;
    int64_t credit = p->ready_credit;
    if (p->state == READY)
        credit += time - p->ready_since;
    int64_t promotion = credit / w->experiment.aging;
    return promotion >= p->priority ? 1 : p->priority - (int)promotion;
}

static int better(const Workload *w, const Process *a, const Process *b, int64_t time)
{
    int pa = effective(w,a,time), pb = effective(w,b,time);
    if (pa != pb)
        return pa < pb;
    if (a->ready_ticket != b->ready_ticket)
        return a->ready_ticket < b->ready_ticket;
    return strcmp(a->id,b->id) < 0;
}

void experiment_schedule(Workload *w, ReadySet *ready, DoctorSlot doctors[DOCTORS],
                         Algorithm scheduler, int64_t time)
{
    if (!w->experiment.aging) {
        schedule(ready,doctors,scheduler,time);
        return;
    }
    /* Aging changes only explicit experiments. Retain input priority for export;
     * promotion uses cumulative READY time, never memory/resource waiting. */
    while (ready->count) {
        int best = 0, slot = -1;
        for (int i = 1; i < ready->count; i++)
            if (better(w,ready->items[i],ready->items[best],time))
                best = i;
        for (int d = 0; d < DOCTORS; d++)
            if (doctors[d].patient == NULL) { slot = d; break; }
        if (slot == -1) {
            if (scheduler != PRIORITY_PREEMPTIVE)
                break;
            slot = 0;
            for (int d = 1; d < DOCTORS; d++) {
                Process *a = doctors[d].patient, *b = doctors[slot].patient;
                if (a->effective_priority > b->effective_priority ||
                    (a->effective_priority == b->effective_priority &&
                     a->ready_ticket > b->ready_ticket))
                    slot = d;
            }
            Process *victim = doctors[slot].patient;
            if (effective(w,ready->items[best],time) >= victim->effective_priority)
                break;
            experiment_ready(w,victim,time);
            victim->doctor = -1;
            ready->items[ready->count++] = victim;
        }
        Process *chosen = ready_remove(ready,best);
        chosen->effective_priority = effective(w,chosen,time);
        chosen->ready_credit += time-chosen->ready_since;
        start_process(chosen,doctors,slot,time);
    }
}

int64_t experiment_next_aging(const Workload *w, int64_t time)
{
    int64_t next = INT64_MAX;
    if (!w->experiment.aging)
        return next;
    for (int i = 0; i < w->count; i++) {
        const Process *p = &w->patients[i];
        if (p->state != READY || effective(w,p,time) == 1)
            continue;
        int64_t credit = p->ready_credit + time-p->ready_since;
        int64_t event = time+w->experiment.aging-credit%w->experiment.aging;
        if (event < next)
            next = event;
    }
    return next;
}

static void json_string(FILE *out, const char *text)
{
    fputc('"',out);
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p == '"' || *p == '\\')
            fprintf(out,"\\%c",*p);
        else if (*p < 32)
            fprintf(out,"\\u%04x",*p);
        else
            fputc(*p,out);
    }
    fputc('"',out);
}

static void mask_names(FILE *out, const ResourceSystem *s, unsigned mask)
{
    fputc('[',out);
    int first = 1;
    for (int r = 0; r < s->count; r++) {
        if (!(mask & (1u << r))) continue;
        if (!first) fputc(',',out);
        json_string(out,s->resources[r].id);
        first = 0;
    }
    fputc(']',out);
}

void experiment_snapshot(Workload *w, const MemoryPool *memory,
                         const DoctorSlot doctors[DOCTORS], int64_t time)
{
    FILE *out = w->experiment.snapshots;
    if (out == NULL) return;
    static const char *states[] = {"NEW","READY","RUNNING","TERMINATED",
                                   "BLOCKED_MEMORY","BLOCKED_RESOURCE"};
    fprintf(out,"{\"step\":%" PRIu64 ",\"time\":%" PRId64 ",\"capacity\":%d,\"slots\":[",
            w->experiment.frames++,time,memory_capacity(memory));
    for (int i = 0; i < memory_capacity(memory); i++) {
        if (i) fputc(',',out);
        if (memory->slots[i]) json_string(out,memory->slots[i]->id);
        else fputs("null",out);
    }
    fputs("],\"doctors\":[",out);
    for (int d = 0; d < DOCTORS; d++) {
        if (d) fputc(',',out);
        if (doctors[d].patient) json_string(out,doctors[d].patient->id);
        else fputs("null",out);
    }
    fputs("],\"patients\":[",out);
    for (int i = 0; i < w->count; i++) {
        Process *p = &w->patients[i];
        if (i) fputc(',',out);
        fputs("{\"id\":",out); json_string(out,p->id);
        fprintf(out,",\"state\":\"%s\",\"priority\":%d,\"effective\":%d,"
                "\"remaining\":%" PRId64 ",\"service\":%d,\"start_slot\":%d,"
                "\"slots\":%d,\"bypasses\":%d,\"waiting\":",
                states[p->state],p->priority,effective(w,p,time),p->remaining,
                p->service,p->space_start,p->space_req,p->memory_bypasses);
        mask_names(out,&w->shared,p->waiting_mask);
        fputs(",\"held\":",out); mask_names(out,&w->shared,p->held);
        fputs(",\"reserved\":",out); mask_names(out,&w->shared,p->reserved);
        fputc('}',out);
    }
    fputs("],\"resources\":[",out);
    for (int r = 0; r < w->shared.count; r++) {
        const SharedResource *resource = &w->shared.resources[r];
        if (r) fputc(',',out);
        fputs("{\"id\":",out); json_string(out,resource->id);
        fputs(",\"owner\":",out);
        if (resource->owner) json_string(out,resource->owner->id);
        else fputs("null",out);
        fputc('}',out);
    }
    fputs("],\"queue\":[",out);
    int first = 1;
    for (Process *p = w->shared.wait_head; p; p = p->wait_next) {
        if (!first) fputc(',',out);
        json_string(out,p->id); first = 0;
    }
    fprintf(out,"],\"recoveries\":%d,\"cycles\":%d}\n",w->shared.recoveries,w->shared.detected_cycles);
}

void experiment_stats(FILE *out, const Workload *w, const MemoryPool *memory)
{
    fprintf(out,"{\"experimental\":%s,\"capacity\":%d,\"search_steps\":%" PRIu64
            ",\"compactions\":%d,\"moved_slots\":%d,\"cycles\":%d,\"recoveries\":%d,"
            "\"aging_interval\":%d,\"max_bypass\":%d,\"resource_fifo\":%s}\n",
            w->experiment.enabled?"true":"false",memory_capacity(memory),memory->search_steps,
            memory->compactions,memory->moved_slots,w->shared.detected_cycles,
            w->shared.recoveries,w->experiment.aging,w->experiment.max_bypass,
            w->shared.fifo?"true":"false");
}
