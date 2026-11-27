# http-perf

基于 libcurl 的 HTTPS 性能对比客户端，用于比较 HTTP/1.1、HTTP/2、HTTP/3
在不同连接复用和并发模式下的 QPS、吞吐、TTFB 和成功率。

完整测试报告（测试程序、流程、三轮结果、握手分析和结论）：

```text
../build-docs/http-perf-test.md
```

程序链接的是本次编译的 curl：

```text
/home/guangguang/curl/curl/build/lib/libcurl.so
```

默认测试地址为 `https://www.taobao.com/`。该站点已验证同时支持
HTTP/1.1、HTTP/2 和 HTTP/3。

## 1. 目录

```text
http-perf/
├── Makefile
├── README.md
├── RESULTS.md              # 三轮完整矩阵的中位数结果
├── .clangd
├── configs/default.ini
├── scripts/run_matrix.sh   # 协议 × 模式完整矩阵
└── src/
    ├── http_perf.h
    ├── main.c              # 参数解析、配置
    ├── bench.c             # libcurl 执行引擎
    ├── stats.c             # 百分位统计
    └── report.c            # 控制台、CSV、JSON
```

## 2. 构建

```bash
cd /home/guangguang/curl/curl/http-perf
make
```

默认使用：

```text
CURL_PREFIX=/home/guangguang/curl/curl/build
```

可覆盖：

```bash
make CURL_PREFIX=/path/to/curl/build
```

生成文件：`build/http-perf`。

## 3. 使用

```bash
./build/http-perf --help
```

单场景示例：

```bash
./build/http-perf \
  --url https://www.taobao.com/ \
  --protocol h2 \
  --mode serial-reuse \
  --requests 30 \
  --warmup 5 \
  --concurrency 4 \
  --output-dir results/example
```

完整矩阵：

```bash
./scripts/run_matrix.sh
```

矩阵脚本会为每个协议 × 模式启动独立进程，避免 DNS 缓存、TLS session
和连接缓存相互影响，并生成合并文件 `summary-all.csv`。

可用环境变量控制矩阵：

```bash
URL=https://www.taobao.com/ \
REQUESTS=30 WARMUP=5 CONCURRENCY=4 \
PROTOCOLS="http1.1 h2 h3" \
MODES="serial-noreuse serial-reuse parallel-reuse multiplex" \
OUT=results/my-run \
./scripts/run_matrix.sh
```

## 4. 协议

| 参数 | 行为 |
|---|---|
| `http1.1` | 强制 HTTP/1.1 over TLS |
| `h2` | 请求 HTTP/2，实际协商不是 h2 时记为协议失败 |
| `h3` | `CURL_HTTP_VERSION_3ONLY`，严格 HTTP/3，不回落 |

## 5. 场景

| 模式 | 并发 | 连接行为 | HTTP/1.1 | HTTP/2 / HTTP/3 |
|---|---|---|---|---|
| `serial-noreuse` | 1 | 每请求新建连接 | 每请求新建 TCP+TLS | 每请求新建连接/QUIC 握手 |
| `serial-reuse` | 1 | 单连接串行复用 | 1 条连接 | 1 条连接，串行流 |
| `parallel-reuse` | N | N 个 worker，各用各的连接 | N 条连接 | N 条连接，禁用多路复用 |
| `multiplex` | N | 单连接并发 | 1 条连接上排队 | 1 条连接上 N 个并发 stream |

说明：

- `serial-*` 模式实际并发为 1，`--concurrency` 对它们不生效；报告中会显示
  `effective 1`。
- `parallel-reuse` 每个 worker 使用独立 easy handle 和独立连接，避免不同
  worker 共用同一条 H2/H3 连接。连接数在报告中体现为 `total(incl. warmup)`。
- `multiplex` 使用一个 multi handle，`CURLMOPT_MAX_HOST_CONNECTIONS=1`，
  H2/H3 设置 `CURLPIPE_MULTIPLEX`，让多个请求共享一条连接。
  HTTP/1.1 不支持多路复用，因此实际是在一条连接上串行排队。
- `parallel-reuse` 和 `multiplex` 的预热次数取
  `max(warmup, concurrency)`，保证每个 worker 都有机会完成首次连接。
- `serial-noreuse` 会设置 `CURLOPT_FRESH_CONNECT`、`CURLOPT_FORBID_REUSE`
  并关闭 TLS session cache，测量完整连接建立成本。
- 默认禁用系统环境代理；需要代理时使用 `--proxy URL`。

## 6. 指标

| 指标 | 定义 |
|---|---|
| QPS | 成功请求数 / 实测墙钟时间 |
| 成功率 | HTTP 2xx、`CURLE_OK` 且协议匹配的请求数 / 实际尝试数 |
| 速度 | 聚合吞吐 = 成功响应总字节 / 墙钟时间；另输出单请求平均下载速度 |
| RTT | 应用层 TTFB = `STARTTRANSFER_TIME - PRETRANSFER_TIME`，输出 mean/min/max/p50/p90/p95/p99 |
| 总耗时 | libcurl `TOTAL_TIME` 的 mean/p50/p95/p99 |
| 连接耗时 | DNS、TCP connect、TLS/QUIC 握手时间 |
| 连接数 | 实测阶段新建连接数，以及包含预热阶段的总连接数 |
| 协议匹配 | 实际 `CURLINFO_HTTP_VERSION` 是否符合指定协议 |
| 错误分布 | curl 错误码和 HTTP 状态码聚合 |

## 7. 输出

指定 `--output-dir` 后生成：

```text
summary-<protocol>-<mode>.csv    # 场景级汇总
summary-<protocol>-<mode>.json   # 场景级汇总，JSON
requests-<protocol>-<mode>.csv   # 每个请求的原始指标
```

矩阵脚本额外生成：

```text
console.txt       # 所有场景控制台输出
summary-all.csv   # 所有场景汇总合并
```

`requests-*.csv` 中每个请求包含：

```text
seq,curl_code,curl_error,http_code,http_version,protocol_match,success,
dns_us,connect_us,appconnect_us,pretransfer_us,starttransfer_us,ttfb_us,
total_us,queue_us,size_download,speed_download,num_connects,conn_id,wall_us
```

注意：`conn_id` 在不同 easy handle 之间不保证全局唯一，因此连接数汇总以
`num_connects`（包含预热）为准，不使用 `conn_id` 去重。

`build/` 和 `results/` 是本地编译/测试生成目录，已在 `.gitignore` 中忽略；
源码、Makefile、脚本和文档保留在版本库中。`.clangd` 是本机编辑器配置，
已忽略。

## 8. 默认值与安全边界

默认：

```text
url         https://www.taobao.com/
protocol    h2
mode        serial-reuse
requests    30
warmup      5
concurrency 4
timeout     10000 ms
connect     5000 ms
```

保护措施：

- 并发超过 4 时输出 warning，程序上限为 64
- 连续 3 次失败，或尝试次数达到 10 后失败率超过 50%，自动停止当前场景
- 每个场景最多 `requests` 个实测请求，不会无限循环
- 矩阵脚本逐个场景串行执行，不会叠加并发

公网测试请控制请求规模，并遵守目标站点使用条款。

## 9. 实现说明

- 串行模式使用 `curl_easy_perform`，同一 easy handle 持续复用连接。
- 并发连接模式使用 pthread，每个 worker 一个 easy handle，各自维护连接。
- 单连接多路复用模式使用 `curl_multi`，显式管理请求完成、移除和重新入队。
- multi 事件循环使用 20ms `curl_multi_poll` 超时。默认 1s 超时在
  “一个连接上排队新 stream”时可能引入约 1s 的假延迟，20ms 可避免该问题。
- 所有报告使用单调时钟计算墙钟时间，延迟指标使用 libcurl 的微秒级
  `CURLINFO_*_TIME_T`。

## 10. 实测结果

三轮默认规模完整矩阵的中位数结果见 [RESULTS.md](RESULTS.md)。

单次公网结果会受 CDN、网络抖动和服务端排队影响，建议多次运行取中位数。
需要稳定复现时，可以后续增加本地 h2/h3 服务作为对照。
