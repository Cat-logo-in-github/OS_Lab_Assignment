#define _POSIX_C_SOURCE 200809L
#include "integrated.h"
#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static int fields(char *line, char **parts, int count)
{
    for (int i = 0; i < count; i++) {
        char *comma = strchr(line, ',');
        if ((i < count - 1 && comma == NULL) ||
            (i == count - 1 && comma != NULL))
            return 0;
        if (comma != NULL)
            *comma = '\0';
        parts[i] = trim(line);
        if (*parts[i] == '\0' || strchr(parts[i], '\r') != NULL)
            return 0;
        if (comma != NULL)
            line = comma + 1;
    }
    return 1;
}

static int valid_id(const char *id)
{
    for (; *id != '\0'; id++)
        if (isspace((unsigned char)*id))
            return 0;
    return 1;
}

/* Every acquisition episode ends with an empty logical held set. Its union
 * becomes the all-or-nothing reservation attached to its first ACQUIRE. */
static int validate_actions(Process *patient)
{
    unsigned held = 0, bundle = 0;
    int first = -1;
    for (int i = 0; i < patient->action_count; i++) {
        ResourceAction *action = &patient->actions[i];
        unsigned bit = 1u << action->resource;
        if (action->acquire) {
            if ((held & bit) != 0)
                return 0;
            if (held == 0)
                first = i;
            held |= bit;
            bundle |= bit;
        } else {
            if ((held & bit) == 0)
                return 0;
            held &= ~bit;
            if (held == 0) {
                patient->actions[first].bundle = bundle;
                bundle = 0;
            }
        }
    }
    return held == 0;
}

int load_workload(const char *filename, Workload *workload)
{
    FILE *fp = fopen(filename, "r");
    if (fp == NULL) {
        perror("Could not open input file");
        return 0;
    }
    char *line = NULL;
    size_t capacity = 0;
    int total, quantum;
    const char *error = "Invalid N or Q header";
    if (read_line(fp, &line, &capacity) != 1 ||
        !parse_integer(trim(line), 1, &total) ||
        read_line(fp, &line, &capacity) != 1 ||
        !parse_integer(trim(line), 1, &quantum))
        goto failure;
    workload->patients = calloc((size_t)total, sizeof(*workload->patients));
    error = "Out of memory while creating patients";
    if (workload->patients == NULL)
        goto failure;

    for (int i = 0; i < total; i++) {
        error = "Expected exactly N seven-field patient records";
        char *part[7];
        if (read_line(fp, &line, &capacity) != 1 || !fields(line, part, 7) ||
            !valid_id(part[0]))
            goto failure;
        Process *p = &workload->patients[i];
        int table;
        error = "Invalid numeric fields or impossible Hospital memory request";
        if (!parse_integer(part[1], 0, &p->arrival) ||
            !parse_integer(part[2], 1, &p->priority) ||
            !parse_integer(part[3], 1, &p->service) ||
            !parse_integer(part[5], 1, &p->space_req) ||
            p->space_req > (workload->experiment.capacity ? workload->experiment.capacity : 6) ||
            !parse_integer(part[6], 0, &table) || table != 0)
            goto failure;
        for (int j = 0; j < i; j++) {
            error = "Duplicate patient ID";
            if (strcmp(workload->patients[j].id, part[0]) == 0)
                goto failure;
        }
        p->id = strdup(part[0]);
        p->category = strdup(part[4]);
        workload->count++;
        error = "Out of memory while reading patients";
        if (p->id == NULL || p->category == NULL)
            goto failure;
        p->state = NEW;
        p->doctor = -1;
        p->space_start = -1;
        p->remaining = p->service;
        p->start = p->completion = p->mem_admit = -1;
    }

    int status;
    do {
        status = read_line(fp, &line, &capacity);
    } while (status == 1 && *trim(line) == '\0');
    error = "Could not read resource definitions";
    if (status == -1)
        goto failure;
    if (status == 1) {
#ifdef A2_ONLY
        error = "Resource sections are only supported by the final executable";
        goto failure;
#endif
        workload->has_resource_section = 1;
        int resources;
        error = "Resource count must be between zero and seven for Hospital";
        if (!parse_integer(trim(line), 0, &resources) || resources > MAX_RESOURCES)
            goto failure;
        for (int i = 0; i < resources; i++) {
            char *part[2];
            int units;
            error = "Invalid resource: use a unique Hospital resource with capacity 1";
            if (read_line(fp, &line, &capacity) != 1 || !fields(line, part, 2) ||
                !parse_integer(part[1], 1, &units) || units != 1)
                goto failure;
            const char *name = hospital_resource_name(part[0]);
            if (name == NULL)
                goto failure;
            for (int j = 0; j < i; j++)
                if (strcmp(workload->shared.resources[j].id, name) == 0)
                    goto failure;
            workload->shared.resources[i].id = name;
            workload->shared.count++;
        }
        int actions;
        error = "Missing or invalid action count after resource definitions";
        if (read_line(fp, &line, &capacity) != 1 ||
            !parse_integer(trim(line), 0, &actions))
            goto failure;
        for (int i = 0; i < actions; i++) {
            char *part[5];
            int offset, units;
            error = "Malformed action: expected ID,WORK_OFFSET,ACTION,RESOURCE_ID,1";
            if (read_line(fp, &line, &capacity) != 1 || !fields(line, part, 5) ||
                !parse_integer(part[1], 0, &offset) ||
                !parse_integer(part[4], 1, &units) || units != 1)
                goto failure;
            int acquire = strcmp(part[2], "ACQUIRE") == 0;
            if (!acquire && strcmp(part[2], "RELEASE") != 0)
                goto failure;
            Process *p = NULL;
            for (int j = 0; j < workload->count; j++)
                if (workload->patients[j].id != NULL &&
                    strcmp(workload->patients[j].id, part[0]) == 0)
                    p = &workload->patients[j];
            int resource = -1;
            for (int j = 0; j < workload->shared.count; j++)
                if (strcmp(workload->shared.resources[j].id, part[3]) == 0)
                    resource = j;
            error = "Action has an unknown process/resource or invalid work-offset order";
            if (p == NULL || resource == -1 || offset > p->service ||
                (p->action_count != 0 &&
                 offset < p->actions[p->action_count - 1].offset))
                goto failure;
            if (p->action_count == p->action_capacity) {
                int next = p->action_capacity == 0 ? 4 :
                    p->action_capacity > INT_MAX / 2 ? INT_MAX : 2 * p->action_capacity;
                ResourceAction *grown = realloc(p->actions, (size_t)next * sizeof(*grown));
                error = "Out of memory while reading resource actions";
                if (grown == NULL)
                    goto failure;
                p->actions = grown;
                p->action_capacity = next;
            }
            p->actions[p->action_count++] = (ResourceAction){offset, acquire, resource, 0};
            workload->action_count++;
        }
    }
    error = "Unexpected data after the specified input records";
    while ((status = read_line(fp, &line, &capacity)) == 1)
        if (*trim(line) != '\0')
            goto failure;
    if (status == -1)
        goto failure;
    error = "Invalid acquisition/release balance (double acquire, unheld release, or unreleased resource)";
    for (int i = 0; i < workload->count; i++)
        if (!validate_actions(&workload->patients[i]))
            goto failure;
    /* ID order also provides the mandated deterministic completion-release order. */
    qsort(workload->patients, (size_t)workload->count,
          sizeof(*workload->patients), result_id_compare);
    free(line);
    fclose(fp);
    return 1;

failure:
    fprintf(stderr, "%s\n", error);
    free(line);
    free_processes(workload->patients, workload->count);
    workload->patients = NULL;
    workload->count = 0;
    fclose(fp);
    return 0;
}
