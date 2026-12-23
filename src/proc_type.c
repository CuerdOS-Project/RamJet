/*
 * RamJet - Rice clone in C
 * Copyright (c) 2026 - Ported from Rust by Alecaishere/CuerdOS Dev. Team
 */
#include "ramjet.h"
#include "parse.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void proc_type_map_init(ProcTypeMap *map) {
    memset(map, 0, sizeof(*map));
}

void proc_type_map_free(ProcTypeMap *map) {
    for (int i = 0; i < PROC_TYPE_MAP_SIZE; i++) {
        ProcTypeEntry *e = map->buckets[i];
        while (e) {
            ProcTypeEntry *next = e->next;
            free(e);
            e = next;
        }
        map->buckets[i] = NULL;
    }
}

void proc_type_map_insert(ProcTypeMap *map, const ProcType *pt) {
    unsigned long idx;
    ProcTypeEntry *e;
    if (!map || !pt || !pt->name[0]) return;
    idx = ramjet_hash(pt->name) % PROC_TYPE_MAP_SIZE;
    for (e = map->buckets[idx]; e; e = e->next) {
        if (strcmp(e->type.name, pt->name) == 0) {
            rj_log(RJ_LOG_WARN,
                   "type '%s' defined more than once; the definition loaded last wins",
                   pt->name);
            e->type = *pt;
            return;
        }
    }
    e = malloc(sizeof(*e));
    if (!e) {
        rj_log(RJ_LOG_ERROR, "out of memory inserting proc type");
        return;
    }
    e->type = *pt;
    e->next = map->buckets[idx];
    map->buckets[idx] = e;
}

const ProcType *proc_type_map_get(const ProcTypeMap *map, const char *name) {
    if (!map || !name) return NULL;
    unsigned long idx = ramjet_hash(name) % PROC_TYPE_MAP_SIZE;
    for (const ProcTypeEntry *e = map->buckets[idx]; e; e = e->next) {
        if (strcmp(e->type.name, name) == 0) return &e->type;
    }
    return NULL;
}

int proc_type_map_count(const ProcTypeMap *map) {
    int count = 0;
    if (!map) return 0;
    for (int i = 0; i < PROC_TYPE_MAP_SIZE; i++)
        for (const ProcTypeEntry *e = map->buckets[i]; e; e = e->next) count++;
    return count;
}

typedef struct { ProcTypeMap *map; } BuildTypesCtx;

static int parse_type_line(const char *json_line, void *user_data) {
    BuildTypesCtx *ctx = user_data;
    ProcType pt;
    int found;

    memset(&pt, 0, sizeof(pt));

    found = json_get_string(json_line, "type", pt.name, sizeof(pt.name));
    if (found <= 0)
        found = json_get_string(json_line, "proc_type", pt.name, sizeof(pt.name));
    if (found <= 0 || !pt.name[0]) {
        rj_log(RJ_LOG_WARN, "type entry has no valid type name");
        return 0;
    }

    json_read_int_field(json_line, "nice", -20, 19, &pt.nice, &pt.has_nice,
                        "type", pt.name);
    json_read_ioclass_field(json_line, &pt.ioclass, &pt.has_ioclass, "type", pt.name);
    json_read_int_field(json_line, "ionice", 0, 7, &pt.ionice, &pt.has_ionice,
                        "type", pt.name);
    json_read_int_field(json_line, "oom_score_adj", -1000, 1000, &pt.oom_score_adj,
                        &pt.has_oom_score_adj, "type", pt.name);
    if (!pt.has_oom_score_adj) /* legacy typo key */
        json_read_int_field(json_line, "oom_scote_adj", -1000, 1000, &pt.oom_score_adj,
                            &pt.has_oom_score_adj, "type", pt.name);

    proc_type_map_insert(ctx->map, &pt);
    return 0;
}

int build_types(ProcTypeMap *map, const char *config_dir) {
    proc_type_map_init(map);
    BuildTypesCtx ctx = { .map = map };
    return walk_config_dir(config_dir, "types", parse_type_line, &ctx);
}
