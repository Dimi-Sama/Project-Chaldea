#include "cpu_topology.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"cpu_topology check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

/* The topology reader on the machine that runs the test: whatever it reports must be self-consistent. */
int main(void) {
    unsigned checks = 0, i, j;
    fgo_cpu_topology t;
    uint32_t p, e, pl;
    char line[256];
    uint64_t top, top1;
    CHECK(fgo_cpu_topology_read(&t) == 0);
    CHECK(t.count >= 1 && t.count <= FGO_CPU_MAX && t.cores >= 1 && t.cores <= t.count && t.classes >= 1);
    for (i = 0; i < t.count; ++i) {
        CHECK(t.cpu[i].core < t.cores && t.cpu[i].efficiency <= t.top_class);
        for (j = 0; j < i; ++j) CHECK(t.cpu[j].logical != t.cpu[i].logical);              /* each logical processor once */
        if (t.cpu[i].smt) CHECK(i > 0 && t.cpu[i - 1].core == t.cpu[i].core);              /* siblings follow their core */
        for (j = 0; j < t.count; ++j) if (t.cpu[j].core == t.cpu[i].core) CHECK(t.cpu[j].efficiency == t.cpu[i].efficiency);
    }
    fgo_cpu_topology_counts(&t, &p, &e, &pl);
    CHECK(p >= 1 && p + e == t.cores && pl >= p && pl <= t.count);
    if (t.classes < 2) CHECK(e == 0 && pl == t.count);
    top = fgo_cpu_topology_top_mask(&t, 0);
    top1 = fgo_cpu_topology_top_mask(&t, 1);
    CHECK(top && (top1 & ~top) == 0);
    { unsigned bits = 0, bits1 = 0; for (i = 0; i < 64; ++i) { bits += (unsigned)((top >> i) & 1); bits1 += (unsigned)((top1 >> i) & 1); }
      CHECK(bits1 == (t.classes < 2 ? t.cores : p)); CHECK(t.classes < 2 ? bits == t.count : bits == pl); }
    fgo_cpu_topology_describe(&t, line, sizeof line);
    CHECK(strstr(line, "logical processors") != NULL);
    printf("%s\ncpu_topology checks passed: %u\n", line, checks);
    return 0;
}
