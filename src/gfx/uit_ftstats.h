// [UIT 0475] Frame-time spread for the 300-frame "[nvn] timing" line: the standard deviation, the mean change from one
// frame to the next (what judder looks like: steady 12/20 ms alternation has a small p50-p95 gap but a large change),
// and the 1% low (the frame rate over the slowest 1% of frames, from their mean interval). Pure, for
// tools/tests/test_ftstats.c.
#pragma once
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct { double mean, sd, mean_change, low1_fps; unsigned n; } uit_ftstats;

static int uit_ft_desc(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x < y) - (x > y); }

// v: the intervals (ms) in the order they came, n of them (at most 4096)
static inline uit_ftstats uit_ft_stats(const double *v, unsigned n) {
    uit_ftstats r = {0};
    if (!n || n > 4096) return r;
    double s = 0, c = 0;
    for (unsigned i = 0; i < n; i++) { s += v[i]; if (i) c += fabs(v[i] - v[i - 1]); }
    r.n = n; r.mean = s / n;
    double q = 0;
    for (unsigned i = 0; i < n; i++) q += (v[i] - r.mean) * (v[i] - r.mean);
    r.sd = sqrt(q / n);
    r.mean_change = n > 1 ? c / (n - 1) : 0;
    double w[4096];
    memcpy(w, v, n * sizeof *w);
    qsort(w, n, sizeof *w, uit_ft_desc);
    unsigned k = n / 100 ? n / 100 : 1;
    double t = 0;
    for (unsigned i = 0; i < k; i++) t += w[i];
    r.low1_fps = t > 0 ? 1000.0 * k / t : 0;
    return r;
}
