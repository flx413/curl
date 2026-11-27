#include "http_perf.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

typedef struct {
  int n;
  int64_t total_bytes;
  int new_connects;
  int total_connects;
  double wall_seconds;
  double qps;
  double throughput_mib_s;
  HpStat ttfb;
  HpStat total;
  HpStat connect;
  HpStat tls;
  HpStat dns;
  HpStat speed;
} ReportData;

static int mkdir_p(const char *path)
{
  char tmp[PATH_MAX];
  size_t len;
  char *p;

  if(!path || !*path)
    return -1;
  len = strlen(path);
  if(len >= sizeof(tmp))
    return -1;
  memcpy(tmp, path, len + 1);

  for(p = tmp + 1; *p; p++) {
    if(*p == '/') {
      *p = '\0';
      if(mkdir(tmp, 0755) != 0 && errno != EEXIST)
        return -1;
      *p = '/';
    }
  }
  if(mkdir(tmp, 0755) != 0 && errno != EEXIST)
    return -1;
  return 0;
}

static int collect_report(const HpScenarioResult *sr, ReportData *rd)
{
  int i;
  int n = sr->successes;
  int ri = 0;
  int64_t *ttfb = NULL;
  int64_t *total = NULL;
  int64_t *connect = NULL;
  int64_t *tls = NULL;
  int64_t *dns = NULL;
  int64_t *speed = NULL;

  memset(rd, 0, sizeof(*rd));
  rd->n = n;

  if(n > 0) {
    ttfb = malloc((size_t)n * sizeof(*ttfb));
    total = malloc((size_t)n * sizeof(*total));
    connect = malloc((size_t)n * sizeof(*connect));
    tls = malloc((size_t)n * sizeof(*tls));
    dns = malloc((size_t)n * sizeof(*dns));
    speed = malloc((size_t)n * sizeof(*speed));
    if(!ttfb || !total || !connect || !tls || !dns || !speed)
      goto out;
  }

  for(i = 0; i < sr->results_cap; i++) {
    const HpRequestResult *rr = &sr->results[i];

    if(!rr->used || !rr->success)
      continue;

    ttfb[ri] = rr->ttfb_us;
    total[ri] = rr->total_us;
    connect[ri] = rr->connect_us;
    tls[ri] = rr->appconnect_us;
    dns[ri] = rr->dns_us;
    speed[ri] = rr->speed_download;
    ri++;

    rd->total_bytes += rr->size_download;
    rd->new_connects += (int)rr->num_connects;
  }

  rd->total_connects = sr->warmup_new_connects + rd->new_connects;
  if(sr->wall_end_us > sr->wall_start_us)
    rd->wall_seconds = (double)(sr->wall_end_us - sr->wall_start_us) / 1000000.0;

  if(rd->wall_seconds > 0.0) {
    rd->qps = (double)n / rd->wall_seconds;
    rd->throughput_mib_s =
        (double)rd->total_bytes / (1024.0 * 1024.0) / rd->wall_seconds;
  }

  if(n > 0 && ri == n) {
    rd->ttfb = hp_stat_i64(ttfb, n);
    rd->total = hp_stat_i64(total, n);
    rd->connect = hp_stat_i64(connect, n);
    rd->tls = hp_stat_i64(tls, n);
    rd->dns = hp_stat_i64(dns, n);
    rd->speed = hp_stat_i64(speed, n);
  }

out:
  free(ttfb);
  free(total);
  free(connect);
  free(tls);
  free(dns);
  free(speed);
  return (n == 0 || ri == n) ? 0 : -1;
}

static double us_to_ms(double us)
{
  return us / 1000.0;
}

static int effective_concurrency(const HpConfig *cfg)
{
  if(cfg->mode == HP_MODE_SERIAL_NOREUSE || cfg->mode == HP_MODE_SERIAL_REUSE)
    return 1;
  return cfg->concurrency;
}

static void print_error_summary(const HpScenarioResult *sr)
{
  int curl_codes[256];
  int http_codes[600];
  int i;
  int printed = 0;
  int shown;

  memset(curl_codes, 0, sizeof(curl_codes));
  memset(http_codes, 0, sizeof(http_codes));

  for(i = 0; i < sr->results_cap; i++) {
    const HpRequestResult *rr = &sr->results[i];
    if(!rr->used || rr->success)
      continue;
    if(rr->result != CURLE_OK) {
      int c = (int)rr->result;
      if(c >= 0 && c < (int)(sizeof(curl_codes) / sizeof(curl_codes[0])))
        curl_codes[c]++;
    }
    else if(rr->response_code >= 0 &&
            rr->response_code < (int)(sizeof(http_codes) / sizeof(http_codes[0]))) {
      http_codes[rr->response_code]++;
    }
  }

  shown = 0;
  for(i = 0; i < (int)(sizeof(curl_codes) / sizeof(curl_codes[0])); i++) {
    if(curl_codes[i] > 0) {
      printf("  curl error %d (%s): %d\n", i, curl_easy_strerror((CURLcode)i),
             curl_codes[i]);
      printed++;
      if(++shown >= 3)
        break;
    }
  }

  shown = 0;
  for(i = 0; i < (int)(sizeof(http_codes) / sizeof(http_codes[0])); i++) {
    if(http_codes[i] > 0) {
      printf("  HTTP status %d: %d\n", i, http_codes[i]);
      printed++;
      if(++shown >= 3)
        break;
    }
  }

  if(sr->protocol_mismatches > 0) {
    printf("  protocol mismatches: %d\n", sr->protocol_mismatches);
    printed++;
  }

  if(!printed)
    printf("  none\n");
}

void hp_print_summary(const HpConfig *cfg, const HpScenarioResult *sr)
{
  ReportData rd;

  if(collect_report(sr, &rd) != 0)
    memset(&rd, 0, sizeof(rd));

  printf("=== %s / %s ===\n", hp_protocol_name(cfg->protocol),
         hp_mode_name(cfg->mode));
  printf("url: %s\n", cfg->url);
  printf("requests: %d  attempted: %d  concurrency: %d (effective %d)  "
         "warmup: %d  aborted: %s\n",
         cfg->requests, sr->attempted, cfg->concurrency,
         effective_concurrency(cfg), cfg->warmup,
         sr->aborted ? "yes" : "no");

  if(sr->warmup_failed)
    printf("warmup failed, measurement skipped\n");

  printf("success: %d/%d (%.2f%%)  protocol mismatches: %d  failures: %d\n",
         sr->successes, sr->attempted,
         sr->attempted > 0 ? (100.0 * sr->successes / sr->attempted) : 0.0,
         sr->protocol_mismatches, sr->failures);

  if(sr->successes == 0) {
    printf("no successful requests\n");
    printf("errors:\n");
    print_error_summary(sr);
    printf("\n");
    return;
  }

  printf("wall: %.3f s  QPS: %.2f  throughput: %.2f MiB/s\n", rd.wall_seconds,
         rd.qps, rd.throughput_mib_s);

  printf("TTFB(ms): mean %.2f  p50 %.2f  p90 %.2f  p95 %.2f  p99 %.2f  "
         "min %.2f  max %.2f\n",
         us_to_ms(rd.ttfb.mean), us_to_ms(rd.ttfb.p50),
         us_to_ms(rd.ttfb.p90), us_to_ms(rd.ttfb.p95),
         us_to_ms(rd.ttfb.p99), us_to_ms(rd.ttfb.min),
         us_to_ms(rd.ttfb.max));

  printf("total(ms): mean %.2f  p50 %.2f  p95 %.2f  p99 %.2f\n",
         us_to_ms(rd.total.mean), us_to_ms(rd.total.p50),
         us_to_ms(rd.total.p95), us_to_ms(rd.total.p99));

  printf("connect(ms): mean %.2f  p50 %.2f  tls(ms): mean %.2f  "
         "dns(ms): mean %.2f\n",
         us_to_ms(rd.connect.mean), us_to_ms(rd.connect.p50),
         us_to_ms(rd.tls.mean), us_to_ms(rd.dns.mean));

  printf("connections: new(measured) %d  total(incl. warmup) %d  "
         "avg per-request speed: %.2f MiB/s\n",
         rd.new_connects, rd.total_connects,
         rd.speed.mean / (1024.0 * 1024.0));

  printf("errors:\n");
  print_error_summary(sr);
  printf("\n");
}

static void csv_write_str(FILE *f, const char *s)
{
  const unsigned char *p;
  int need_quote = 0;

  if(!s)
    s = "";
  for(p = (const unsigned char *)s; *p; p++) {
    if(*p == ',' || *p == '"' || *p == '\n' || *p == '\r') {
      need_quote = 1;
      break;
    }
  }

  if(!need_quote) {
    fputs(s, f);
    return;
  }

  fputc('"', f);
  for(p = (const unsigned char *)s; *p; p++) {
    if(*p == '"')
      fputc('"', f);
    fputc(*p, f);
  }
  fputc('"', f);
}

static void json_write_str(FILE *f, const char *s)
{
  const unsigned char *p;

  if(!s)
    s = "";
  fputc('"', f);
  for(p = (const unsigned char *)s; *p; p++) {
    switch(*p) {
    case '"':
      fputs("\\\"", f);
      break;
    case '\\':
      fputs("\\\\", f);
      break;
    case '\b':
      fputs("\\b", f);
      break;
    case '\f':
      fputs("\\f", f);
      break;
    case '\n':
      fputs("\\n", f);
      break;
    case '\r':
      fputs("\\r", f);
      break;
    case '\t':
      fputs("\\t", f);
      break;
    default:
      if(*p < 0x20)
        fprintf(f, "\\u%04x", *p);
      else
        fputc(*p, f);
      break;
    }
  }
  fputc('"', f);
}

static int make_path(char *buf, size_t buflen, const char *dir,
                     const char *name, const char *ext)
{
  int n = snprintf(buf, buflen, "%s/%s.%s", dir, name, ext);
  return (n > 0 && (size_t)n < buflen) ? 0 : -1;
}

static int write_summary_csv(const HpConfig *cfg, const HpScenarioResult *sr,
                             const ReportData *rd)
{
  char path[PATH_MAX];
  char name[128];
  FILE *f;
  double rate = sr->attempted > 0
                    ? 100.0 * (double)sr->successes / (double)sr->attempted
                    : 0.0;

  snprintf(name, sizeof(name), "summary-%s-%s",
           hp_protocol_name(cfg->protocol), hp_mode_name(cfg->mode));
  if(make_path(path, sizeof(path), cfg->output_dir, name, "csv") != 0)
    return -1;

  f = fopen(path, "w");
  if(!f)
    return -1;

  fputs("protocol,mode,url,requests,attempted,successes,success_rate,"
        "protocol_mismatches,aborted,warmup_failed,wall_seconds,qps,"
        "throughput_mib_s,ttfb_mean_ms,ttfb_p50_ms,ttfb_p90_ms,"
        "ttfb_p95_ms,ttfb_p99_ms,total_mean_ms,total_p50_ms,"
        "total_p95_ms,total_p99_ms,connect_mean_ms,tls_mean_ms,"
        "dns_mean_ms,avg_download_mib_s,new_connects_measured,"
        "total_connects_incl_warmup,effective_concurrency\n",
        f);

  fprintf(f, "%s,%s,", hp_protocol_name(cfg->protocol),
          hp_mode_name(cfg->mode));
  csv_write_str(f, cfg->url);
  fprintf(f, ",%d,%d,%d,%.2f,%d,%d,%d,%.6f,%.3f,%.3f",
          cfg->requests, sr->attempted, sr->successes, rate,
          sr->protocol_mismatches, sr->aborted, sr->warmup_failed,
          rd->wall_seconds, rd->qps, rd->throughput_mib_s);
  fprintf(f, ",%.3f,%.3f,%.3f,%.3f,%.3f",
          us_to_ms(rd->ttfb.mean), us_to_ms(rd->ttfb.p50),
          us_to_ms(rd->ttfb.p90), us_to_ms(rd->ttfb.p95),
          us_to_ms(rd->ttfb.p99));
  fprintf(f, ",%.3f,%.3f,%.3f,%.3f",
          us_to_ms(rd->total.mean), us_to_ms(rd->total.p50),
          us_to_ms(rd->total.p95), us_to_ms(rd->total.p99));
  fprintf(f, ",%.3f,%.3f,%.3f",
          us_to_ms(rd->connect.mean), us_to_ms(rd->tls.mean),
          us_to_ms(rd->dns.mean));
  fprintf(f, ",%.3f,%d,%d,%d\n",
          rd->speed.mean / (1024.0 * 1024.0), rd->new_connects,
          rd->total_connects, effective_concurrency(cfg));

  fclose(f);
  return 0;
}

static int write_requests_csv(const HpConfig *cfg, const HpScenarioResult *sr)
{
  char path[PATH_MAX];
  char name[128];
  FILE *f;
  int i;

  snprintf(name, sizeof(name), "requests-%s-%s",
           hp_protocol_name(cfg->protocol), hp_mode_name(cfg->mode));
  if(make_path(path, sizeof(path), cfg->output_dir, name, "csv") != 0)
    return -1;

  f = fopen(path, "w");
  if(!f)
    return -1;

  fputs("seq,curl_code,curl_error,http_code,http_version,protocol_match,"
        "success,dns_us,connect_us,appconnect_us,pretransfer_us,"
        "starttransfer_us,ttfb_us,total_us,queue_us,size_download,"
        "speed_download,num_connects,conn_id,wall_us\n",
        f);

  for(i = 0; i < sr->results_cap; i++) {
    const HpRequestResult *rr = &sr->results[i];
    if(!rr->used)
      continue;
    fprintf(f, "%d,%d,", rr->seq, (int)rr->result);
    csv_write_str(f, rr->error);
    fprintf(f, ",%ld,%s,%d,%d",
            rr->response_code, hp_http_version_name(rr->http_version),
            rr->protocol_match, rr->success);
    fprintf(f, ",%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld",
            (long long)rr->dns_us, (long long)rr->connect_us,
            (long long)rr->appconnect_us, (long long)rr->pretransfer_us,
            (long long)rr->starttransfer_us, (long long)rr->ttfb_us,
            (long long)rr->total_us, (long long)rr->queue_us,
            (long long)rr->size_download, (long long)rr->speed_download);
    fprintf(f, ",%ld,%lld,%lld\n", rr->num_connects,
            (long long)rr->conn_id, (long long)rr->wall_us);
  }

  fclose(f);
  return 0;
}

static void json_write_stat(FILE *f, const char *name, const HpStat *st,
                            int to_ms)
{
  double div = to_ms ? 1000.0 : 1.0;
  fprintf(f,
          "    \"%s\": {\"mean\": %.3f, \"p50\": %.3f, \"p90\": %.3f, "
          "\"p95\": %.3f, \"p99\": %.3f, \"min\": %.3f, \"max\": %.3f, "
          "\"stddev\": %.3f}",
          name, st->mean / div, st->p50 / div, st->p90 / div, st->p95 / div,
          st->p99 / div, st->min / div, st->max / div, st->stddev / div);
}

static int write_summary_json(const HpConfig *cfg, const HpScenarioResult *sr,
                              const ReportData *rd)
{
  char path[PATH_MAX];
  char name[128];
  FILE *f;
  double rate = sr->attempted > 0
                    ? 100.0 * (double)sr->successes / (double)sr->attempted
                    : 0.0;

  snprintf(name, sizeof(name), "summary-%s-%s",
           hp_protocol_name(cfg->protocol), hp_mode_name(cfg->mode));
  if(make_path(path, sizeof(path), cfg->output_dir, name, "json") != 0)
    return -1;

  f = fopen(path, "w");
  if(!f)
    return -1;

  fputs("{\n", f);
  fputs("  \"protocol\": ", f);
  json_write_str(f, hp_protocol_name(cfg->protocol));
  fputs(",\n  \"mode\": ", f);
  json_write_str(f, hp_mode_name(cfg->mode));
  fputs(",\n  \"url\": ", f);
  json_write_str(f, cfg->url);
  fprintf(f, ",\n  \"requests\": %d,\n  \"attempted\": %d,\n"
             "  \"successes\": %d,\n  \"success_rate\": %.3f,\n"
             "  \"protocol_mismatches\": %d,\n  \"aborted\": %s,\n"
             "  \"warmup_failed\": %s,\n  \"wall_seconds\": %.6f,\n"
             "  \"qps\": %.3f,\n  \"throughput_mib_s\": %.3f,\n",
          cfg->requests, sr->attempted, sr->successes, rate,
          sr->protocol_mismatches, sr->aborted ? "true" : "false",
          sr->warmup_failed ? "true" : "false", rd->wall_seconds, rd->qps,
          rd->throughput_mib_s);

  json_write_stat(f, "ttfb_ms", &rd->ttfb, 1);
  fputs(",\n", f);
  json_write_stat(f, "total_ms", &rd->total, 1);
  fputs(",\n", f);
  json_write_stat(f, "connect_ms", &rd->connect, 1);
  fputs(",\n", f);
  json_write_stat(f, "tls_ms", &rd->tls, 1);
  fputs(",\n", f);
  json_write_stat(f, "dns_ms", &rd->dns, 1);
  fputs(",\n", f);
  json_write_stat(f, "download_bytes_s", &rd->speed, 0);
  fprintf(f,
          ",\n  \"configured_concurrency\": %d,\n"
          "  \"effective_concurrency\": %d,\n"
          "  \"connections\": {\"new_measured\": %d, "
          "\"total_including_warmup\": %d},\n"
          "  \"total_bytes\": %lld\n}\n",
          cfg->concurrency, effective_concurrency(cfg),
          rd->new_connects, rd->total_connects, (long long)rd->total_bytes);

  fclose(f);
  return 0;
}

int hp_write_reports(const HpConfig *cfg, const HpScenarioResult *sr)
{
  ReportData rd;

  if(mkdir_p(cfg->output_dir) != 0) {
    fprintf(stderr, "cannot create output directory: %s\n", cfg->output_dir);
    return -1;
  }

  if(collect_report(sr, &rd) != 0)
    memset(&rd, 0, sizeof(rd));

  if(write_summary_csv(cfg, sr, &rd) != 0)
    return -1;
  if(write_requests_csv(cfg, sr) != 0)
    return -1;
  if(write_summary_json(cfg, sr, &rd) != 0)
    return -1;

  return 0;
}
