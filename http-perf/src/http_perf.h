#ifndef HTTP_PERF_H
#define HTTP_PERF_H

#include <curl/curl.h>
#include <stdint.h>
#include <stddef.h>
#include <stdatomic.h>
#include <pthread.h>

#define HP_USER_AGENT_MAX 160
#define HP_CONN_ID_MAX 1024
#define HP_ERRBUF_SIZE CURL_ERROR_SIZE

typedef enum {
  HP_PROTO_H1 = 0,
  HP_PROTO_H2,
  HP_PROTO_H3
} HpProtocol;

typedef enum {
  HP_MODE_SERIAL_NOREUSE = 0,
  HP_MODE_SERIAL_REUSE,
  HP_MODE_PARALLEL_REUSE,
  HP_MODE_MULTIPLEX
} HpMode;

typedef struct {
  char *url;
  char *proxy;
  HpProtocol protocol;
  HpMode mode;
  int requests;
  int warmup;
  int concurrency;
  long connect_timeout_ms;
  long timeout_ms;
  char *output_dir;
  int insecure;
  int cache_bust;
  int verbose;
  char user_agent[HP_USER_AGENT_MAX];
} HpConfig;

typedef struct {
  int used;
  int seq;
  CURLcode result;
  char error[HP_ERRBUF_SIZE];
  long response_code;
  long http_version;
  int protocol_match;
  int success;
  int64_t dns_us;
  int64_t connect_us;
  int64_t appconnect_us;
  int64_t pretransfer_us;
  int64_t starttransfer_us;
  int64_t ttfb_us;
  int64_t total_us;
  int64_t queue_us;
  int64_t size_download;
  int64_t speed_download;
  long num_connects;
  int64_t conn_id;
  int64_t wall_us;
} HpRequestResult;

typedef struct {
  const HpConfig *cfg;
  HpRequestResult *results;
  int results_cap;
  int attempted;
  int successes;
  int failures;
  int protocol_mismatches;
  int aborted;
  int warmup_failed;
  int warmup_new_connects;
  int64_t wall_start_us;
  int64_t wall_end_us;
} HpScenarioResult;

typedef struct {
  double mean;
  double min;
  double max;
  double p50;
  double p90;
  double p95;
  double p99;
  double stddev;
} HpStat;

int64_t hp_now_us(void);

const char *hp_protocol_name(HpProtocol p);
const char *hp_mode_name(HpMode m);
long hp_expected_http_version(HpProtocol p);
const char *hp_http_version_name(long v);

int hp_run_benchmark(const HpConfig *cfg, HpScenarioResult *sr);
void hp_finalize_counts(HpScenarioResult *sr);
HpStat hp_stat_i64(const int64_t *values, int n);
void hp_print_summary(const HpConfig *cfg, const HpScenarioResult *sr);
int hp_write_reports(const HpConfig *cfg, const HpScenarioResult *sr);

#endif
