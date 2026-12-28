#ifndef FGO_CPU_TOPOLOGY_H
#define FGO_CPU_TOPOLOGY_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Processor topology of the host, read at run time. Nothing about a particular
   machine is compiled in: hybrid processors (performance and efficiency cores), simultaneous multithreading and the number
   of logical processors are what the operating system reports.

   efficiency: the operating system's own ranking of a core, 0 = the least performant class; on a hybrid processor the
   performance cores have the highest class. On a processor with one class every core has class 0.
   smt: 0 for the first logical processor of a core, 1.. for its siblings.

   Windows: GetLogicalProcessorInformationEx(RelationProcessorCore), processor group 0 only (at most 64 logical
   processors; the rest are counted in `ignored`). Linux: /sys/devices/system/cpu (core_cpus_list or thread_siblings_list,
   cpu_capacity where the kernel reports it, else the Intel hybrid lists /sys/devices/cpu_core/cpus and cpu_atom/cpus);
   written, not yet compiled on Linux. */
enum { FGO_CPU_MAX = 64 };
typedef struct { uint8_t logical, core, efficiency, smt; } fgo_cpu_logical;
typedef struct {
    uint32_t count, cores, ignored;
    uint8_t classes, top_class;          /* number of distinct efficiency classes; the highest one */
    fgo_cpu_logical cpu[FGO_CPU_MAX];
} fgo_cpu_topology;

/* 0 on success; -1 if the system gave nothing usable (out is then a single-class topology of `count` processors, or empty). */
int fgo_cpu_topology_read(fgo_cpu_topology *out);
/* Logical processors of the top efficiency class (all processors on a single-class machine); smt_first_only keeps one
   logical processor per core. Bit i = logical processor i of group 0. */
uint64_t fgo_cpu_topology_top_mask(const fgo_cpu_topology *, int smt_first_only);
/* Counts per class: performance cores = cores of the top class, efficient cores = the others (0 on a single-class machine). */
void fgo_cpu_topology_counts(const fgo_cpu_topology *, uint32_t *performance_cores, uint32_t *efficient_cores, uint32_t *performance_logical);
/* Human-readable one-line summary for logs. */
void fgo_cpu_topology_describe(const fgo_cpu_topology *, char *out, uint32_t capacity);

#ifdef __cplusplus
}
#endif
#endif
