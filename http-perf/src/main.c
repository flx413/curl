#include "http_perf.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void free_config(HpConfig *cfg)
{
  free(cfg->url);
  free(cfg->proxy);
  free(cfg->output_dir);
  memset(cfg, 0, sizeof(*cfg));
}

static int set_string(char **dst, const char *value)
{
  char *copy = strdup(value ? value : "");
  if(!copy)
    return -1;
  free(*dst);
  *dst = copy;
  return 0;
}

static char *trim(char *s)
{
  char *end;
  while(*s && isspace((unsigned char)*s))
    s++;
  end = s + strlen(s);
  while(end > s && isspace((unsigned char)end[-1]))
    *--end = '\0';
  return s;
}

static int parse_bool(const char *s, int *out)
{
  if(!strcasecmp(s, "1") || !strcasecmp(s, "true") ||
     !strcasecmp(s, "yes") || !strcasecmp(s, "on")) {
    *out = 1;
    return 0;
  }
  if(!strcasecmp(s, "0") || !strcasecmp(s, "false") ||
     !strcasecmp(s, "no") || !strcasecmp(s, "off")) {
    *out = 0;
    return 0;
  }
  return -1;
}

static int parse_protocol(const char *s, HpProtocol *out)
{
  if(!strcasecmp(s, "http1.1") || !strcasecmp(s, "http/1.1") ||
     !strcasecmp(s, "h1.1") || !strcasecmp(s, "h1") ||
     !strcasecmp(s, "http1")) {
    *out = HP_PROTO_H1;
    return 0;
  }
  if(!strcasecmp(s, "h2") || !strcasecmp(s, "http2") ||
     !strcasecmp(s, "http/2")) {
    *out = HP_PROTO_H2;
    return 0;
  }
  if(!strcasecmp(s, "h3") || !strcasecmp(s, "http3") ||
     !strcasecmp(s, "http/3")) {
    *out = HP_PROTO_H3;
    return 0;
  }
  return -1;
}

static int parse_mode(const char *s, HpMode *out)
{
  if(!strcasecmp(s, "serial-noreuse") || !strcasecmp(s, "noreuse") ||
     !strcasecmp(s, "no-reuse")) {
    *out = HP_MODE_SERIAL_NOREUSE;
    return 0;
  }
  if(!strcasecmp(s, "serial-reuse") || !strcasecmp(s, "reuse") ||
     !strcasecmp(s, "keepalive")) {
    *out = HP_MODE_SERIAL_REUSE;
    return 0;
  }
  if(!strcasecmp(s, "parallel-reuse") || !strcasecmp(s, "parallel") ||
     !strcasecmp(s, "parallel-conn")) {
    *out = HP_MODE_PARALLEL_REUSE;
    return 0;
  }
  if(!strcasecmp(s, "multiplex") || !strcasecmp(s, "mux")) {
    *out = HP_MODE_MULTIPLEX;
    return 0;
  }
  return -1;
}

static int apply_kv(HpConfig *cfg, const char *key, const char *value)
{
  if(!strcasecmp(key, "url"))
    return set_string(&cfg->url, value);
  if(!strcasecmp(key, "proxy")) {
    if(!*value)
      return set_string(&cfg->proxy, NULL);
    return set_string(&cfg->proxy, value);
  }
  if(!strcasecmp(key, "protocol") || !strcasecmp(key, "proto"))
    return parse_protocol(value, &cfg->protocol);
  if(!strcasecmp(key, "mode"))
    return parse_mode(value, &cfg->mode);
  if(!strcasecmp(key, "requests"))
    return sscanf(value, "%d", &cfg->requests) == 1 ? 0 : -1;
  if(!strcasecmp(key, "warmup"))
    return sscanf(value, "%d", &cfg->warmup) == 1 ? 0 : -1;
  if(!strcasecmp(key, "concurrency"))
    return sscanf(value, "%d", &cfg->concurrency) == 1 ? 0 : -1;
  if(!strcasecmp(key, "connect_timeout_ms"))
    return sscanf(value, "%ld", &cfg->connect_timeout_ms) == 1 ? 0 : -1;
  if(!strcasecmp(key, "timeout_ms"))
    return sscanf(value, "%ld", &cfg->timeout_ms) == 1 ? 0 : -1;
  if(!strcasecmp(key, "output_dir"))
    return set_string(&cfg->output_dir, value);
  if(!strcasecmp(key, "insecure"))
    return parse_bool(value, &cfg->insecure);
  if(!strcasecmp(key, "cache_bust"))
    return parse_bool(value, &cfg->cache_bust);
  if(!strcasecmp(key, "verbose"))
    return parse_bool(value, &cfg->verbose);
  return -1;
}

static int load_config_file(HpConfig *cfg, const char *path, int required)
{
  FILE *f;
  char line[4096];

  f = fopen(path, "r");
  if(!f) {
    if(required) {
      fprintf(stderr, "cannot open config file: %s\n", path);
      return -1;
    }
    return 0;
  }

  while(fgets(line, sizeof(line), f)) {
    char *s = trim(line);
    char *eq;
    char *key;
    char *value;

    if(!*s || *s == '#' || *s == ';')
      continue;
    eq = strchr(s, '=');
    if(!eq)
      continue;
    *eq = '\0';
    key = trim(s);
    value = trim(eq + 1);
    if(apply_kv(cfg, key, value) != 0) {
      fprintf(stderr, "invalid config entry: %s=%s\n", key, value);
      fclose(f);
      return -1;
    }
  }

  fclose(f);
  return 0;
}

static const char *option_value(const char *arg, const char *name,
                                int *i, int argc, char **argv)
{
  size_t len = strlen(name);
  if(!strncmp(arg, name, len) && arg[len] == '=')
    return arg + len + 1;
  if(!strcmp(arg, name)) {
    if(*i + 1 >= argc) {
      fprintf(stderr, "missing value for %s\n", name);
      return NULL;
    }
    return argv[++(*i)];
  }
  return NULL;
}

static void usage(const char *prog)
{
  printf("Usage: %s [options]\n", prog);
  printf("\n");
  printf("  --url URL                    request URL (default https://www.taobao.com/)\n");
  printf("  --protocol http1.1|h2|h3     protocol (default h2; h1.1 also accepted)\n");
  printf("  --mode MODE                  serial-noreuse | serial-reuse |\n");
  printf("                               parallel-reuse | multiplex\n");
  printf("  --requests N                 measured requests (default 30)\n");
  printf("  --warmup N                   warmup requests (default 5)\n");
  printf("  --concurrency N              parallel workers/streams (default 4, max 64)\n");
  printf("  --connect-timeout-ms N       connect timeout (default 5000)\n");
  printf("  --timeout-ms N               total transfer timeout (default 10000)\n");
  printf("  --output-dir DIR             CSV/JSON output directory (default results)\n");
  printf("  --proxy URL                  use proxy; default disables proxy and env proxy\n");
  printf("  --insecure                   disable TLS certificate verification\n");
  printf("  --cache-bust                 add a unique query parameter per request\n");
  printf("  --verbose                    enable libcurl verbose output\n");
  printf("  --config FILE                load key=value defaults from FILE\n");
  printf("  --help                       show this help\n");
  printf("\n");
  printf("Notes:\n");
  printf("  parallel-reuse and multiplex use max(warmup, concurrency) warmup requests\n");
  printf("  so that every worker has a chance to establish its connection.\n");
}

static int config_defaults(HpConfig *cfg)
{
  const curl_version_info_data *vi;

  memset(cfg, 0, sizeof(*cfg));
  cfg->url = strdup("https://www.taobao.com/");
  cfg->output_dir = strdup("results");
  cfg->protocol = HP_PROTO_H2;
  cfg->mode = HP_MODE_SERIAL_REUSE;
  cfg->requests = 30;
  cfg->warmup = 5;
  cfg->concurrency = 4;
  cfg->connect_timeout_ms = 5000;
  cfg->timeout_ms = 10000;
  cfg->insecure = 0;
  cfg->cache_bust = 0;
  cfg->verbose = 0;

  vi = curl_version_info(CURLVERSION_NOW);
  snprintf(cfg->user_agent, sizeof(cfg->user_agent), "curl/%s http-perf/0.1",
           vi && vi->version ? vi->version : "unknown");

  if(!cfg->url || !cfg->output_dir) {
    free_config(cfg);
    return -1;
  }
  return 0;
}

static int parse_args(HpConfig *cfg, int argc, char **argv)
{
  int i;
  const char *v;

  for(i = 1; i < argc; i++) {
    const char *arg = argv[i];

    if(!strcmp(arg, "--help") || !strcmp(arg, "-h")) {
      usage(argv[0]);
      return 1;
    }
    if(!strcmp(arg, "--config")) {
      i++;
      continue;
    }
    if(!strncmp(arg, "--config=", 9))
      continue;
    if((v = option_value(arg, "--url", &i, argc, argv)) != NULL) {
      if(set_string(&cfg->url, v) != 0)
        return -1;
    }
    else if((v = option_value(arg, "--protocol", &i, argc, argv)) != NULL) {
      if(parse_protocol(v, &cfg->protocol) != 0) {
        fprintf(stderr, "invalid protocol: %s\n", v);
        return -1;
      }
    }
    else if((v = option_value(arg, "--mode", &i, argc, argv)) != NULL) {
      if(parse_mode(v, &cfg->mode) != 0) {
        fprintf(stderr, "invalid mode: %s\n", v);
        return -1;
      }
    }
    else if((v = option_value(arg, "--requests", &i, argc, argv)) != NULL) {
      if(sscanf(v, "%d", &cfg->requests) != 1)
        return -1;
    }
    else if((v = option_value(arg, "--warmup", &i, argc, argv)) != NULL) {
      if(sscanf(v, "%d", &cfg->warmup) != 1)
        return -1;
    }
    else if((v = option_value(arg, "--concurrency", &i, argc, argv)) != NULL) {
      if(sscanf(v, "%d", &cfg->concurrency) != 1)
        return -1;
    }
    else if((v = option_value(arg, "--connect-timeout-ms", &i, argc, argv)) != NULL) {
      if(sscanf(v, "%ld", &cfg->connect_timeout_ms) != 1)
        return -1;
    }
    else if((v = option_value(arg, "--timeout-ms", &i, argc, argv)) != NULL) {
      if(sscanf(v, "%ld", &cfg->timeout_ms) != 1)
        return -1;
    }
    else if((v = option_value(arg, "--output-dir", &i, argc, argv)) != NULL) {
      if(set_string(&cfg->output_dir, v) != 0)
        return -1;
    }
    else if((v = option_value(arg, "--proxy", &i, argc, argv)) != NULL) {
      if(set_string(&cfg->proxy, v) != 0)
        return -1;
    }
    else if(!strcmp(arg, "--insecure")) {
      cfg->insecure = 1;
    }
    else if(!strcmp(arg, "--cache-bust")) {
      cfg->cache_bust = 1;
    }
    else if(!strcmp(arg, "--verbose")) {
      cfg->verbose = 1;
    }
    else {
      fprintf(stderr, "unknown option: %s\n", arg);
      usage(argv[0]);
      return -1;
    }
  }

  return 0;
}

int main(int argc, char **argv)
{
  HpConfig cfg;
  HpScenarioResult sr;
  const char *config_path = NULL;
  int i;
  int rc;

  curl_global_init(CURL_GLOBAL_DEFAULT);

  if(config_defaults(&cfg) != 0) {
    fprintf(stderr, "out of memory\n");
    curl_global_cleanup();
    return 1;
  }

  for(i = 1; i < argc; i++) {
    const char *v = option_value(argv[i], "--config", &i, argc, argv);
    if(v) {
      config_path = v;
      break;
    }
  }
  if(config_path && load_config_file(&cfg, config_path, 1) != 0) {
    free_config(&cfg);
    curl_global_cleanup();
    return 1;
  }

  rc = parse_args(&cfg, argc, argv);
  if(rc == 1) {
    free_config(&cfg);
    curl_global_cleanup();
    return 0;
  }
  if(rc != 0) {
    free_config(&cfg);
    curl_global_cleanup();
    return 1;
  }

  if(cfg.requests <= 0 || cfg.warmup < 0 || cfg.concurrency <= 0 ||
     cfg.concurrency > 64 || cfg.connect_timeout_ms <= 0 ||
     cfg.timeout_ms <= 0 || !cfg.url || !*cfg.url || !cfg.output_dir ||
     !*cfg.output_dir) {
    fprintf(stderr, "invalid parameters\n");
    free_config(&cfg);
    curl_global_cleanup();
    return 1;
  }

  if(cfg.concurrency > 4)
    fprintf(stderr,
            "warning: concurrency=%d is above the default safety limit of 4; "
            "make sure this is intentional\n",
            cfg.concurrency);

  memset(&sr, 0, sizeof(sr));
  sr.results = calloc((size_t)cfg.requests, sizeof(*sr.results));
  if(!sr.results) {
    fprintf(stderr, "out of memory\n");
    free_config(&cfg);
    curl_global_cleanup();
    return 1;
  }
  sr.results_cap = cfg.requests;

  if(hp_run_benchmark(&cfg, &sr) != 0) {
    fprintf(stderr, "benchmark failed\n");
    free(sr.results);
    free_config(&cfg);
    curl_global_cleanup();
    return 1;
  }

  hp_finalize_counts(&sr);
  hp_print_summary(&cfg, &sr);

  if(hp_write_reports(&cfg, &sr) != 0) {
    fprintf(stderr, "failed to write reports under %s\n", cfg.output_dir);
    free(sr.results);
    free_config(&cfg);
    curl_global_cleanup();
    return 1;
  }

  printf("reports written to %s\n", cfg.output_dir);

  free(sr.results);
  free_config(&cfg);
  curl_global_cleanup();
  return 0;
}
