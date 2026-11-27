#include "http_perf.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

static int cmp_i64(const void *a, const void *b)
{
  int64_t va = *(const int64_t *)a;
  int64_t vb = *(const int64_t *)b;
  if(va < vb)
    return -1;
  if(va > vb)
    return 1;
  return 0;
}

static int percentile_index(int n, int pct)
{
  int idx;
  if(n <= 0)
    return 0;
  idx = (int)(((long long)pct * n + 99) / 100) - 1;
  if(idx < 0)
    idx = 0;
  if(idx >= n)
    idx = n - 1;
  return idx;
}

HpStat hp_stat_i64(const int64_t *values, int n)
{
  HpStat st;
  int64_t *copy;
  int i;
  double sum = 0.0;
  double var = 0.0;

  memset(&st, 0, sizeof(st));
  if(!values || n <= 0)
    return st;

  copy = malloc((size_t)n * sizeof(*copy));
  if(!copy)
    return st;
  memcpy(copy, values, (size_t)n * sizeof(*copy));
  qsort(copy, (size_t)n, sizeof(*copy), cmp_i64);

  for(i = 0; i < n; i++)
    sum += (double)copy[i];
  st.mean = sum / (double)n;
  st.min = (double)copy[0];
  st.max = (double)copy[n - 1];
  st.p50 = (double)copy[percentile_index(n, 50)];
  st.p90 = (double)copy[percentile_index(n, 90)];
  st.p95 = (double)copy[percentile_index(n, 95)];
  st.p99 = (double)copy[percentile_index(n, 99)];

  for(i = 0; i < n; i++) {
    double d = (double)copy[i] - st.mean;
    var += d * d;
  }
  st.stddev = n > 1 ? sqrt(var / (double)n) : 0.0;

  free(copy);
  return st;
}
