#include "cpu_topology.h"
#include <stdio.h>
#include <string.h>

static void finish(fgo_cpu_topology *t) {
    uint32_t i;
    uint8_t seen[256] = {0};
    t->classes = 0;
    t->top_class = 0;
    for (i = 0; i < t->count; ++i) {
        if (!seen[t->cpu[i].efficiency]) { seen[t->cpu[i].efficiency] = 1; ++t->classes; }
        if (t->cpu[i].efficiency > t->top_class) t->top_class = t->cpu[i].efficiency;
    }
}

#ifdef _WIN32
#include <windows.h>
#include <stdlib.h>
int fgo_cpu_topology_read(fgo_cpu_topology *t) {
    DWORD bytes = 0;
    unsigned char *buf, *at;
    memset(t, 0, sizeof *t);
    GetLogicalProcessorInformationEx(RelationProcessorCore, NULL, &bytes);
    if (!bytes || !(buf = (unsigned char *)malloc(bytes))) return -1;
    if (!GetLogicalProcessorInformationEx(RelationProcessorCore, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf, &bytes)) { free(buf); return -1; }
    for (at = buf; at < buf + bytes; at += ((PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)at)->Size) {
        PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX e = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)at;
        WORD g;
        uint8_t smt = 0;
        if (e->Relationship != RelationProcessorCore) continue;
        for (g = 0; g < e->Processor.GroupCount; ++g) {
            KAFFINITY mask = e->Processor.GroupMask[g].Mask;
            unsigned bit;
            for (bit = 0; bit < 64; ++bit) {
                if (!(mask & ((KAFFINITY)1 << bit))) continue;
                if (e->Processor.GroupMask[g].Group != 0 || t->count >= FGO_CPU_MAX) { ++t->ignored; continue; }
                t->cpu[t->count].logical = (uint8_t)bit;
                t->cpu[t->count].core = (uint8_t)t->cores;
                t->cpu[t->count].efficiency = e->Processor.EfficiencyClass;
                t->cpu[t->count].smt = smt++;
                ++t->count;
            }
        }
        ++t->cores;
    }
    free(buf);
    finish(t);
    return t->count ? 0 : -1;
}
#else
#include <stdlib.h>
#include <unistd.h>
static int read_line(const char *path, char *out, size_t cap) {
    FILE *f = fopen(path, "r");
    size_t n;
    if (!f) return -1;
    n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = 0;
    return (int)n;
}
/* "0-3,8,10-11" -> bit set */
static uint64_t parse_list(const char *s) {
    uint64_t m = 0;
    while (*s) {
        char *end;
        long a = strtol(s, &end, 10), b;
        if (end == s) break;
        b = a;
        if (*end == '-') b = strtol(end + 1, &end, 10);
        for (; a <= b && a < 64; ++a) if (a >= 0) m |= (uint64_t)1 << a;
        s = *end == ',' ? end + 1 : end;
        if (*s == '\n') break;
    }
    return m;
}
int fgo_cpu_topology_read(fgo_cpu_topology *t) {
    char path[128], line[512];
    uint64_t done = 0, big = 0;
    long n = sysconf(_SC_NPROCESSORS_CONF), i, j;
    int have_capacity = 0, have_big = 0;
    unsigned capacity[FGO_CPU_MAX] = {0};
    memset(t, 0, sizeof *t);
    if (n <= 0) return -1;
    if (n > FGO_CPU_MAX) { t->ignored = (uint32_t)(n - FGO_CPU_MAX); n = FGO_CPU_MAX; }
    if (read_line("/sys/devices/cpu_core/cpus", line, sizeof line) > 0) { big = parse_list(line); have_big = 1; }
    for (i = 0; i < n; ++i) {
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%ld/cpu_capacity", i);
        if (read_line(path, line, sizeof line) > 0) { capacity[i] = (unsigned)strtoul(line, NULL, 10); have_capacity = 1; }
    }
    for (i = 0; i < n; ++i) {
        uint64_t siblings;
        uint8_t smt = 0;
        if (done & ((uint64_t)1 << i)) continue;
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%ld/topology/core_cpus_list", i);
        if (read_line(path, line, sizeof line) <= 0) {
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%ld/topology/thread_siblings_list", i);
            if (read_line(path, line, sizeof line) <= 0) snprintf(line, sizeof line, "%ld", i);
        }
        siblings = parse_list(line) | ((uint64_t)1 << i);
        for (j = 0; j < n; ++j) {
            uint8_t eff = 0;
            if (!(siblings & ((uint64_t)1 << j))) continue;
            if (have_capacity) eff = (uint8_t)(capacity[j] >> 4 > 255 ? 255 : capacity[j] >> 4);
            else if (have_big) eff = (big >> j) & 1 ? 1 : 0;
            t->cpu[t->count].logical = (uint8_t)j;
            t->cpu[t->count].core = (uint8_t)t->cores;
            t->cpu[t->count].efficiency = eff;
            t->cpu[t->count].smt = smt++;
            ++t->count;
            done |= (uint64_t)1 << j;
        }
        ++t->cores;
    }
    finish(t);
    return t->count ? 0 : -1;
}
#endif

uint64_t fgo_cpu_topology_top_mask(const fgo_cpu_topology *t, int smt_first_only) {
    uint64_t m = 0;
    uint32_t i;
    for (i = 0; i < t->count; ++i)
        if (t->cpu[i].efficiency == t->top_class && (!smt_first_only || t->cpu[i].smt == 0)) m |= (uint64_t)1 << t->cpu[i].logical;
    return m;
}

void fgo_cpu_topology_counts(const fgo_cpu_topology *t, uint32_t *perf_cores, uint32_t *eff_cores, uint32_t *perf_logical) {
    uint32_t i, p = 0, e = 0, pl = 0;
    for (i = 0; i < t->count; ++i) {
        const int top = t->classes < 2 || t->cpu[i].efficiency == t->top_class;
        if (top) ++pl;
        if (t->cpu[i].smt == 0) { if (top) ++p; else ++e; }
    }
    if (perf_cores) *perf_cores = p;
    if (eff_cores) *eff_cores = e;
    if (perf_logical) *perf_logical = pl;
}

void fgo_cpu_topology_describe(const fgo_cpu_topology *t, char *out, uint32_t cap) {
    uint32_t p, e, pl;
    fgo_cpu_topology_counts(t, &p, &e, &pl);
    snprintf(out, cap, "%u logical processors on %u cores; %u efficiency class(es); %s%u performance core(s) (%u logical), %u efficient core(s)%s",
             t->count, t->cores, t->classes, t->classes > 1 ? "hybrid: " : "", p, pl, e, t->ignored ? " (some processors outside group 0 not counted)" : "");
}
