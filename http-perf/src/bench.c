#include "http_perf.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int64_t hp_now_us(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000000LL + (int64_t)ts.tv_nsec / 1000LL;
}

const char *hp_protocol_name(HpProtocol p)
{
  switch(p) {
  case HP_PROTO_H1:
    return "http1.1";
  case HP_PROTO_H2:
    return "h2";
  case HP_PROTO_H3:
    return "h3";
  default:
    return "unknown";
  }
}

const char *hp_mode_name(HpMode m)
{
  switch(m) {
  case HP_MODE_SERIAL_NOREUSE:
    return "serial-noreuse";
  case HP_MODE_SERIAL_REUSE:
    return "serial-reuse";
  case HP_MODE_PARALLEL_REUSE:
    return "parallel-reuse";
  case HP_MODE_MULTIPLEX:
    return "multiplex";
  default:
    return "unknown";
  }
}

long hp_expected_http_version(HpProtocol p)
{
  switch(p) {
  case HP_PROTO_H1:
    return CURL_HTTP_VERSION_1_1;
  case HP_PROTO_H2:
    return CURL_HTTP_VERSION_2_0;
  case HP_PROTO_H3:
    return CURL_HTTP_VERSION_3;
  default:
    return CURL_HTTP_VERSION_NONE;
  }
}

const char *hp_http_version_name(long v)
{
  switch(v) {
  case CURL_HTTP_VERSION_1_0:
    return "HTTP/1.0";
  case CURL_HTTP_VERSION_1_1:
    return "HTTP/1.1";
  case CURL_HTTP_VERSION_2_0:
    return "HTTP/2";
  case CURL_HTTP_VERSION_3:
    return "HTTP/3";
  default:
    return "unknown";
  }
}

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
  size_t len = size * nmemb;
  int64_t *bytes = userdata;
  (void)ptr;
  if(bytes)
    *bytes += (int64_t)len;
  return len;
}

static char *build_url(const HpConfig *cfg, int seq)
{
  size_t len;
  char *url;

  if(!cfg->cache_bust)
    return strdup(cfg->url);

  len = strlen(cfg->url) + 160;
  url = malloc(len);
  if(!url)
    return NULL;
  snprintf(url, len, "%s%shp_seq=%d&hp_ts=%lld", cfg->url,
           strchr(cfg->url, '?') ? "&" : "?", seq,
           (long long)hp_now_us());
  return url;
}

static CURLcode configure_easy(CURL *easy, const HpConfig *cfg)
{
  CURLcode rc;
  long version;

  switch(cfg->protocol) {
  case HP_PROTO_H1:
    version = CURL_HTTP_VERSION_1_1;
    break;
  case HP_PROTO_H2:
    version = CURL_HTTP_VERSION_2_0;
    break;
  case HP_PROTO_H3:
    version = CURL_HTTP_VERSION_3ONLY;
    break;
  default:
    version = CURL_HTTP_VERSION_1_1;
    break;
  }

#define HP_SETOPT(opt, val)                                                   \
  do {                                                                        \
    rc = curl_easy_setopt(easy, (opt), (val));                                \
    if(rc != CURLE_OK)                                                        \
      return rc;                                                              \
  } while(0)

  HP_SETOPT(CURLOPT_HTTP_VERSION, version);
  HP_SETOPT(CURLOPT_HTTPGET, 1L);
  HP_SETOPT(CURLOPT_FOLLOWLOCATION, 0L);
  HP_SETOPT(CURLOPT_MAXREDIRS, 0L);
  HP_SETOPT(CURLOPT_NOSIGNAL, 1L);
  HP_SETOPT(CURLOPT_TIMEOUT_MS, cfg->timeout_ms);
  HP_SETOPT(CURLOPT_CONNECTTIMEOUT_MS, cfg->connect_timeout_ms);
  HP_SETOPT(CURLOPT_ACCEPT_ENCODING, "identity");
  HP_SETOPT(CURLOPT_USERAGENT, cfg->user_agent);
  HP_SETOPT(CURLOPT_WRITEFUNCTION, write_cb);
  HP_SETOPT(CURLOPT_PROXY, cfg->proxy ? cfg->proxy : "");
  HP_SETOPT(CURLOPT_SSL_VERIFYPEER, cfg->insecure ? 0L : 1L);
  HP_SETOPT(CURLOPT_SSL_VERIFYHOST, cfg->insecure ? 0L : 2L);
  HP_SETOPT(CURLOPT_VERBOSE, cfg->verbose ? 1L : 0L);

  if(cfg->mode == HP_MODE_SERIAL_NOREUSE) {
    HP_SETOPT(CURLOPT_FRESH_CONNECT, 1L);
    HP_SETOPT(CURLOPT_FORBID_REUSE, 1L);
    HP_SETOPT(CURLOPT_SSL_SESSIONID_CACHE, 0L);
  }
  else {
    HP_SETOPT(CURLOPT_FRESH_CONNECT, 0L);
    HP_SETOPT(CURLOPT_FORBID_REUSE, 0L);
    HP_SETOPT(CURLOPT_SSL_SESSIONID_CACHE, 1L);
  }

#undef HP_SETOPT

  return CURLE_OK;
}

static CURLcode prepare_request(CURL *easy, const HpConfig *cfg, int seq,
                                HpRequestResult *rr, int64_t *bytes)
{
  CURLcode rc;
  char *url = build_url(cfg, seq);

  if(!url)
    return CURLE_OUT_OF_MEMORY;

  memset(rr, 0, sizeof(*rr));
  rr->seq = seq;
  rr->conn_id = -1;
  *bytes = 0;

  rc = curl_easy_setopt(easy, CURLOPT_URL, url);
  free(url);
  if(rc != CURLE_OK)
    return rc;

  rc = curl_easy_setopt(easy, CURLOPT_WRITEDATA, bytes);
  if(rc != CURLE_OK)
    return rc;

  return curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, rr->error);
}

static int64_t getinfo_i64(CURL *easy, CURLINFO info)
{
  curl_off_t value = 0;
  if(curl_easy_getinfo(easy, info, &value) != CURLE_OK)
    return 0;
  return (int64_t)value;
}

static void capture_result(CURL *easy, CURLcode res, const HpConfig *cfg,
                           HpRequestResult *rr, int64_t start_us,
                           int64_t end_us)
{
  long lv = 0;
  long expected = hp_expected_http_version(cfg->protocol);

  rr->used = 1;
  rr->result = res;
  rr->wall_us = end_us - start_us;
  if(rr->wall_us < 0)
    rr->wall_us = 0;

  if(res != CURLE_OK && rr->error[0] == '\0')
    snprintf(rr->error, sizeof(rr->error), "%s", curl_easy_strerror(res));

  if(curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &lv) == CURLE_OK)
    rr->response_code = lv;
  if(curl_easy_getinfo(easy, CURLINFO_HTTP_VERSION, &lv) == CURLE_OK)
    rr->http_version = lv;
  if(curl_easy_getinfo(easy, CURLINFO_NUM_CONNECTS, &lv) == CURLE_OK)
    rr->num_connects = lv;

  rr->dns_us = getinfo_i64(easy, CURLINFO_NAMELOOKUP_TIME_T);
  rr->connect_us = getinfo_i64(easy, CURLINFO_CONNECT_TIME_T);
  rr->appconnect_us = getinfo_i64(easy, CURLINFO_APPCONNECT_TIME_T);
  rr->pretransfer_us = getinfo_i64(easy, CURLINFO_PRETRANSFER_TIME_T);
  rr->starttransfer_us = getinfo_i64(easy, CURLINFO_STARTTRANSFER_TIME_T);
  rr->total_us = getinfo_i64(easy, CURLINFO_TOTAL_TIME_T);
  rr->queue_us = getinfo_i64(easy, CURLINFO_QUEUE_TIME_T);
  rr->size_download = getinfo_i64(easy, CURLINFO_SIZE_DOWNLOAD_T);
  rr->speed_download = getinfo_i64(easy, CURLINFO_SPEED_DOWNLOAD_T);

  rr->conn_id = -1;
  {
    curl_off_t cid = -1;
    if(curl_easy_getinfo(easy, CURLINFO_CONN_ID, &cid) == CURLE_OK)
      rr->conn_id = (int64_t)cid;
  }

  rr->ttfb_us = rr->starttransfer_us - rr->pretransfer_us;
  if(rr->ttfb_us < 0)
    rr->ttfb_us = 0;

  if(res == CURLE_OK && rr->http_version == expected)
    rr->protocol_match = 1;

  rr->success = (res == CURLE_OK && rr->response_code >= 200 &&
                 rr->response_code < 300 && rr->protocol_match);
}

static CURLcode do_request_serial(CURL *easy, const HpConfig *cfg, int seq,
                                  HpRequestResult *rr)
{
  int64_t bytes = 0;
  int64_t start_us;
  int64_t end_us;
  CURLcode rc = prepare_request(easy, cfg, seq, rr, &bytes);

  if(rc != CURLE_OK) {
    rr->used = 1;
    rr->result = rc;
    rr->success = 0;
    snprintf(rr->error, sizeof(rr->error), "%s", curl_easy_strerror(rc));
    return rc;
  }

  start_us = hp_now_us();
  rc = curl_easy_perform(easy);
  end_us = hp_now_us();
  capture_result(easy, rc, cfg, rr, start_us, end_us);
  return rc;
}

static int run_serial(const HpConfig *cfg, HpScenarioResult *sr)
{
  CURL *easy;
  CURLcode rc;
  int i;
  int attempted = 0;
  int failures = 0;
  int consecutive = 0;

  easy = curl_easy_init();
  if(!easy) {
    fprintf(stderr, "curl_easy_init failed\n");
    return -1;
  }

  rc = configure_easy(easy, cfg);
  if(rc != CURLE_OK) {
    fprintf(stderr, "configure_easy failed: %s\n", curl_easy_strerror(rc));
    curl_easy_cleanup(easy);
    return -1;
  }

  for(i = 0; i < cfg->warmup; i++) {
    HpRequestResult wr;
    do_request_serial(easy, cfg, -(i + 1), &wr);
    sr->warmup_new_connects += (int)wr.num_connects;
    if(!wr.success) {
      if(++consecutive >= 3) {
        sr->warmup_failed = 1;
        sr->aborted = 1;
        goto done;
      }
    }
    else {
      consecutive = 0;
    }
  }

  consecutive = 0;
  sr->wall_start_us = hp_now_us();
  for(i = 0; i < cfg->requests; i++) {
    HpRequestResult *rr = &sr->results[i];
    do_request_serial(easy, cfg, i, rr);
    attempted++;
    if(!rr->success) {
      failures++;
      consecutive++;
    }
    else {
      consecutive = 0;
    }
    if(consecutive >= 3 || (attempted >= 10 && failures * 2 > attempted)) {
      sr->aborted = 1;
      break;
    }
  }
  sr->wall_end_us = hp_now_us();

done:
  curl_easy_cleanup(easy);
  return 0;
}

typedef struct {
  atomic_int attempts;
  atomic_int failures;
} SharedCounters;

typedef struct {
  const HpConfig *cfg;
  HpScenarioResult *sr;
  int wid;
  int warmup_quota;
  int measured_quota;
  int warmup_connects;
  int offset;
  pthread_mutex_t *gate_mu;
  pthread_cond_t *gate_cv;
  int *gate_ready;
  int *gate_start;
  int gate_workers;
  atomic_int *abort_flag;
  SharedCounters *counters;
} WorkerArg;

static void worker_gate_wait(WorkerArg *w)
{
  pthread_mutex_lock(w->gate_mu);
  (*w->gate_ready)++;
  pthread_cond_broadcast(w->gate_cv);
  while(!*w->gate_start)
    pthread_cond_wait(w->gate_cv, w->gate_mu);
  pthread_mutex_unlock(w->gate_mu);
}

static void *worker_main(void *ptr)
{
  WorkerArg *w = ptr;
  const HpConfig *cfg = w->cfg;
  HpScenarioResult *sr = w->sr;
  CURL *easy;
  CURLcode rc;
  int i;
  int consecutive = 0;

  easy = curl_easy_init();
  if(!easy) {
    atomic_store(w->abort_flag, 1);
    worker_gate_wait(w);
    return NULL;
  }

  rc = configure_easy(easy, cfg);
  if(rc != CURLE_OK) {
    fprintf(stderr, "worker %d: configure_easy failed: %s\n", w->wid,
            curl_easy_strerror(rc));
    atomic_store(w->abort_flag, 1);
    curl_easy_cleanup(easy);
    worker_gate_wait(w);
    return NULL;
  }

  for(i = 0; i < w->warmup_quota; i++) {
    HpRequestResult wr;
    do_request_serial(easy, cfg, -(w->wid * 100000 + i + 1), &wr);
    w->warmup_connects += (int)wr.num_connects;
    if(!wr.success) {
      if(++consecutive >= 3) {
        atomic_store(w->abort_flag, 1);
        break;
      }
    }
    else {
      consecutive = 0;
    }
  }

  worker_gate_wait(w);

  consecutive = 0;
  for(i = 0; i < w->measured_quota; i++) {
    HpRequestResult *rr;
    int attempts;
    int failures;

    if(atomic_load(w->abort_flag))
      break;

    rr = &sr->results[w->offset + i];
    do_request_serial(easy, cfg, w->offset + i, rr);

    attempts = atomic_fetch_add(&w->counters->attempts, 1) + 1;
    if(!rr->success) {
      failures = atomic_fetch_add(&w->counters->failures, 1) + 1;
      consecutive++;
    }
    else {
      failures = atomic_load(&w->counters->failures);
      consecutive = 0;
    }

    if(consecutive >= 3 || (attempts >= 10 && failures * 2 > attempts))
      atomic_store(w->abort_flag, 1);
  }

  curl_easy_cleanup(easy);
  return NULL;
}

static int run_parallel(const HpConfig *cfg, HpScenarioResult *sr)
{
  int n = cfg->concurrency;
  pthread_t *tids;
  WorkerArg *args;
  pthread_mutex_t gate_mu = PTHREAD_MUTEX_INITIALIZER;
  pthread_cond_t gate_cv = PTHREAD_COND_INITIALIZER;
  int gate_ready = 0;
  int gate_start = 0;
  atomic_int abort_flag;
  SharedCounters counters;
  int base;
  int rem;
  int warmup_total;
  int wbase;
  int wrem;
  int offset = 0;
  int created = 0;
  int i;

  if(n <= 0)
    return -1;

  tids = calloc((size_t)n, sizeof(*tids));
  args = calloc((size_t)n, sizeof(*args));
  if(!tids || !args) {
    free(tids);
    free(args);
    return -1;
  }

  atomic_init(&abort_flag, 0);
  atomic_init(&counters.attempts, 0);
  atomic_init(&counters.failures, 0);

  base = cfg->requests / n;
  rem = cfg->requests % n;

  warmup_total = cfg->warmup;
  if(warmup_total < n)
    warmup_total = n;
  wbase = warmup_total / n;
  wrem = warmup_total % n;

  for(i = 0; i < n; i++) {
    args[i].cfg = cfg;
    args[i].sr = sr;
    args[i].wid = i;
    args[i].warmup_quota = wbase + (i < wrem ? 1 : 0);
    args[i].measured_quota = base + (i < rem ? 1 : 0);
    args[i].warmup_connects = 0;
    args[i].offset = offset;
    offset += args[i].measured_quota;
    args[i].gate_mu = &gate_mu;
    args[i].gate_cv = &gate_cv;
    args[i].gate_ready = &gate_ready;
    args[i].gate_start = &gate_start;
    args[i].gate_workers = n;
    args[i].abort_flag = &abort_flag;
    args[i].counters = &counters;
  }

  for(i = 0; i < n; i++) {
    if(pthread_create(&tids[i], NULL, worker_main, &args[i]) != 0) {
      fprintf(stderr, "pthread_create failed for worker %d\n", i);
      atomic_store(&abort_flag, 1);
      break;
    }
    created++;
  }

  if(created == 0) {
    free(tids);
    free(args);
    return -1;
  }

  pthread_mutex_lock(&gate_mu);
  while(gate_ready < created)
    pthread_cond_wait(&gate_cv, &gate_mu);
  sr->wall_start_us = hp_now_us();
  gate_start = 1;
  pthread_cond_broadcast(&gate_cv);
  pthread_mutex_unlock(&gate_mu);

  for(i = 0; i < created; i++)
    pthread_join(tids[i], NULL);

  for(i = 0; i < created; i++)
    sr->warmup_new_connects += args[i].warmup_connects;

  sr->wall_end_us = hp_now_us();
  sr->aborted = atomic_load(&abort_flag);

  pthread_mutex_destroy(&gate_mu);
  pthread_cond_destroy(&gate_cv);
  free(tids);
  free(args);
  return 0;
}

typedef struct {
  CURL *easy;
  const HpConfig *cfg;
  HpScenarioResult *sr;
  int index;
  int remaining;
  int issued;
  int64_t bytes;
  int64_t start_us;
  HpRequestResult *rr;
  HpRequestResult warmup_rr;
} MultiCtx;

static int begin_multi(MultiCtx *ctx, CURLM *multi, int seq, int warmup)
{
  HpRequestResult *rr;
  CURLcode rc;
  CURLMcode mrc;

  rr = warmup ? &ctx->warmup_rr : &ctx->sr->results[seq];
  rc = prepare_request(ctx->easy, ctx->cfg, seq, rr, &ctx->bytes);
  if(rc != CURLE_OK) {
    rr->used = 1;
    rr->result = rc;
    rr->success = 0;
    snprintf(rr->error, sizeof(rr->error), "%s", curl_easy_strerror(rc));
    ctx->rr = rr;
    return -1;
  }

  ctx->rr = rr;
  ctx->start_us = hp_now_us();
  mrc = curl_multi_add_handle(multi, ctx->easy);
  if(mrc != CURLM_OK) {
    rr->used = 1;
    rr->result = CURLE_FAILED_INIT;
    rr->success = 0;
    snprintf(rr->error, sizeof(rr->error), "%s", curl_multi_strerror(mrc));
    return -1;
  }
  return 0;
}

static int multi_phase(CURLM *multi, MultiCtx *ctxs, int n,
                       const int *quotas, int warmup, int *next_seq,
                       HpScenarioResult *sr, atomic_int *abort_flag)
{
  int i;
  int running = 0;
  int active = 0;
  int consecutive = 0;
  int attempted = 0;
  int failures = 0;

  for(i = 0; i < n; i++) {
    ctxs[i].remaining = quotas[i];
    ctxs[i].issued = 0;
    if(quotas[i] > 0) {
      int seq;
      if(warmup)
        seq = -(100000 + i * 1000 + ctxs[i].issued);
      else
        seq = (*next_seq)++;
      ctxs[i].issued++;
      if(begin_multi(&ctxs[i], multi, seq, warmup) != 0) {
        atomic_store(abort_flag, 1);
        ctxs[i].remaining = 0;
      }
      else {
        active++;
      }
    }
  }

  curl_multi_perform(multi, &running);
  while(active > 0) {
    CURLMsg *msg;
    int left;

    while((msg = curl_multi_info_read(multi, &left)) != NULL) {
      MultiCtx *ctx = NULL;
      int64_t now;

      if(msg->msg != CURLMSG_DONE)
        continue;

      curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, &ctx);
      if(!ctx)
        continue;

      now = hp_now_us();
      capture_result(msg->easy_handle, msg->data.result, ctx->cfg, ctx->rr,
                     ctx->start_us, now);
      curl_multi_remove_handle(multi, ctx->easy);
      active--;

      if(warmup) {
        sr->warmup_new_connects += (int)ctx->rr->num_connects;
        if(!ctx->rr->success) {
          if(++consecutive >= 3)
            atomic_store(abort_flag, 1);
        }
        else {
          consecutive = 0;
        }
      }
      else {
        attempted++;
        if(!ctx->rr->success) {
          failures++;
          consecutive++;
        }
        else {
          consecutive = 0;
        }
        if(consecutive >= 3 ||
           (attempted >= 10 && failures * 2 > attempted))
          atomic_store(abort_flag, 1);
      }

      if(ctx->remaining > 0)
        ctx->remaining--;

      if(!atomic_load(abort_flag) && ctx->remaining > 0) {
        int seq;
        if(warmup)
          seq = -(100000 + ctx->index * 1000 + ctx->issued);
        else
          seq = (*next_seq)++;
        ctx->issued++;
        if(begin_multi(ctx, multi, seq, warmup) != 0)
          atomic_store(abort_flag, 1);
        else
          active++;
      }
    }

    curl_multi_perform(multi, &running);
    if(active == 0)
      break;

    {
      int numfds = 0;
      curl_multi_poll(multi, NULL, 0, 20, &numfds);
    }
  }

  return 0;
}

static int run_multiplex(const HpConfig *cfg, HpScenarioResult *sr)
{
  int n = cfg->concurrency;
  CURLM *multi;
  MultiCtx *ctxs;
  int *measured_quotas;
  int *warmup_quotas;
  int base;
  int rem;
  int warmup_total;
  int wbase;
  int wrem;
  int next_seq = 0;
  atomic_int abort_flag;
  int i;

  if(n <= 0)
    return -1;

  multi = curl_multi_init();
  ctxs = calloc((size_t)n, sizeof(*ctxs));
  measured_quotas = calloc((size_t)n, sizeof(*measured_quotas));
  warmup_quotas = calloc((size_t)n, sizeof(*warmup_quotas));
  if(!multi || !ctxs || !measured_quotas || !warmup_quotas) {
    if(multi)
      curl_multi_cleanup(multi);
    free(ctxs);
    free(measured_quotas);
    free(warmup_quotas);
    return -1;
  }

  atomic_init(&abort_flag, 0);
  curl_multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS, 1L);
  curl_multi_setopt(multi, CURLMOPT_MAXCONNECTS, 1L);

  if(cfg->protocol == HP_PROTO_H1) {
    curl_multi_setopt(multi, CURLMOPT_PIPELINING, (long)CURLPIPE_NOTHING);
  }
  else {
    curl_multi_setopt(multi, CURLMOPT_PIPELINING, (long)CURLPIPE_MULTIPLEX);
    curl_multi_setopt(multi, CURLMOPT_MAX_CONCURRENT_STREAMS, (long)(n * 4));
  }

  base = cfg->requests / n;
  rem = cfg->requests % n;
  warmup_total = cfg->warmup;
  if(warmup_total < n)
    warmup_total = n;
  wbase = warmup_total / n;
  wrem = warmup_total % n;

  for(i = 0; i < n; i++) {
    ctxs[i].cfg = cfg;
    ctxs[i].sr = sr;
    ctxs[i].index = i;
    measured_quotas[i] = base + (i < rem ? 1 : 0);
    warmup_quotas[i] = wbase + (i < wrem ? 1 : 0);
    ctxs[i].easy = curl_easy_init();
    if(!ctxs[i].easy) {
      fprintf(stderr, "curl_easy_init failed for multiplex handle %d\n", i);
      goto fail;
    }
    if(configure_easy(ctxs[i].easy, cfg) != CURLE_OK) {
      fprintf(stderr, "configure_easy failed for multiplex handle %d\n", i);
      goto fail;
    }
    curl_easy_setopt(ctxs[i].easy, CURLOPT_PRIVATE, &ctxs[i]);
  }

  if(multi_phase(multi, ctxs, n, warmup_quotas, 1, &next_seq, sr,
                 &abort_flag) != 0)
    goto fail;

  if(atomic_load(&abort_flag)) {
    sr->warmup_failed = 1;
    sr->aborted = 1;
    goto done;
  }

  next_seq = 0;
  sr->wall_start_us = hp_now_us();
  multi_phase(multi, ctxs, n, measured_quotas, 0, &next_seq, sr, &abort_flag);
  sr->wall_end_us = hp_now_us();
  sr->aborted = atomic_load(&abort_flag);

done:
  for(i = 0; i < n; i++) {
    if(ctxs[i].easy)
      curl_easy_cleanup(ctxs[i].easy);
  }
  curl_multi_cleanup(multi);
  free(ctxs);
  free(measured_quotas);
  free(warmup_quotas);
  return 0;

fail:
  sr->aborted = 1;
  for(i = 0; i < n; i++) {
    if(ctxs[i].easy)
      curl_easy_cleanup(ctxs[i].easy);
  }
  curl_multi_cleanup(multi);
  free(ctxs);
  free(measured_quotas);
  free(warmup_quotas);
  return -1;
}

int hp_run_benchmark(const HpConfig *cfg, HpScenarioResult *sr)
{
  sr->cfg = cfg;
  sr->attempted = 0;
  sr->successes = 0;
  sr->failures = 0;
  sr->protocol_mismatches = 0;
  sr->aborted = 0;
  sr->warmup_failed = 0;
  sr->warmup_new_connects = 0;
  sr->wall_start_us = 0;
  sr->wall_end_us = 0;
  sr->results_cap = cfg->requests;

  switch(cfg->mode) {
  case HP_MODE_SERIAL_NOREUSE:
  case HP_MODE_SERIAL_REUSE:
    return run_serial(cfg, sr);
  case HP_MODE_PARALLEL_REUSE:
    return run_parallel(cfg, sr);
  case HP_MODE_MULTIPLEX:
    return run_multiplex(cfg, sr);
  default:
    return -1;
  }
}

void hp_finalize_counts(HpScenarioResult *sr)
{
  int i;

  sr->attempted = 0;
  sr->successes = 0;
  sr->failures = 0;
  sr->protocol_mismatches = 0;

  for(i = 0; i < sr->results_cap; i++) {
    HpRequestResult *rr = &sr->results[i];
    if(!rr->used)
      continue;
    sr->attempted++;
    if(rr->success)
      sr->successes++;
    else
      sr->failures++;
    if(rr->result == CURLE_OK && !rr->protocol_match)
      sr->protocol_mismatches++;
  }

  if(sr->aborted && sr->attempted == 0)
    sr->warmup_failed = 1;
}
