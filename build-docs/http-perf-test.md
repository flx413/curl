# HTTP/1.1 / HTTP/2 / HTTP/3 性能测试报告

本文档记录基于本地编译 curl/libcurl 的 HTTP 性能测试程序、完整测试流程、
三轮实测结果和结论。

## 1. 结论摘要

- 测试程序位于 `/home/guangguang/curl/curl/http-perf/`
- 默认 URL：`https://www.taobao.com/`
- 覆盖 3 种协议 × 4 种连接/并发模式
- 每个场景每轮实测 30 次、预热 5 次，共运行 3 轮
- 全部 12 个场景成功率 100%，协议匹配率 100%
- `serial-noreuse` 下 HTTP/3 最慢：QPS 14.42，HTTP/1.1 和 HTTP/2 约 30
- 复用连接后 HTTP/3 恢复正常：`serial-reuse` QPS 62.09，略高于 HTTP/2 的 58.74
- HTTP/3 慢在**连接建立**，不是数据传输：三种协议握手后的 TTFB 都在 8 ms 左右

## 2. 测试环境与版本

| 项目 | 值 |
|---|---|
| 环境 | WSL2，Ubuntu 22.04.2 LTS |
| 内核 | `6.18.40.1-microsoft-standard-WSL2` |
| 编译器 | GCC 11.4.0 |
| CPU | 12 线程 |
| curl | 8.23.0-DEV，分支 `release/curl-8_23_0` |
| OpenSSL | 3.5.0 |
| nghttp2 | 1.68.1 |
| ngtcp2 | 1.26.0，分支 `release/v1.26.0` |
| nghttp3 | 1.19.0，分支 `release/v1.19.0` |
| curl 构建目录 | `/home/guangguang/curl/curl/build` |
| 测试程序目录 | `/home/guangguang/curl/curl/http-perf` |

curl 运行库：

```text
libcurl/8.23.0-DEV OpenSSL/3.5.0 zlib/1.2.11 zstd/1.4.8
nghttp2/1.68.1 ngtcp2/1.26.0 nghttp3/1.19.0
Features: alt-svc AsynchDNS HSTS HTTP2 HTTP3 HTTPS-proxy IPv6
          Largefile libz SSL threadsafe UnixSockets zstd
```

## 3. 测试程序

### 3.1 位置与构建

```text
/home/guangguang/curl/curl/http-perf/
├── Makefile
├── README.md
├── RESULTS.md
├── configs/default.ini
├── scripts/run_matrix.sh
└── src/
    ├── http_perf.h
    ├── main.c
    ├── bench.c
    ├── stats.c
    └── report.c
```

构建：

```bash
cd /home/guangguang/curl/curl/http-perf
make
```

生成：

```text
build/http-perf
```

程序默认链接：

```text
/home/guangguang/curl/curl/build/lib/libcurl.so
```

并通过 `RUNPATH` 加载本次编译的 OpenSSL、nghttp2、ngtcp2、nghttp3。

### 3.2 代码职责

| 文件 | 职责 |
|---|---|
| `main.c` | 参数解析、INI 配置、默认值、场景调度 |
| `bench.c` | libcurl easy/multi 执行、连接复用、并发、计时 |
| `stats.c` | 均值、最小值、最大值、标准差、p50/p90/p95/p99 |
| `report.c` | 控制台表格、CSV、JSON、错误分布 |

### 3.3 协议控制

| 参数 | 实现 |
|---|---|
| `http1.1` | `CURL_HTTP_VERSION_1_1`，强制 HTTP/1.1 over TLS |
| `h2` | `CURL_HTTP_VERSION_2_0`，并校验实际协议为 HTTP/2 |
| `h3` | `CURL_HTTP_VERSION_3ONLY`，严格 HTTP/3，不回落 |

HTTP/2 如果实际协商成 HTTP/1.1，会被标记为协议不匹配，不计入成功；
HTTP/3 不会悄悄回落到 HTTP/2。

### 3.4 测试场景

| 模式 | 并发 | 连接行为 | HTTP/1.1 | HTTP/2 / HTTP/3 |
|---|---|---|---|---|
| `serial-noreuse` | 1 | 每个请求新建连接 | 每请求 TCP+TLS | 每请求 QUIC 握手 |
| `serial-reuse` | 1 | 单连接串行复用 | 1 条连接 | 1 条连接，串行流 |
| `parallel-reuse` | N | N 个 worker，各自独立连接 | N 条连接 | N 条连接，禁用多路复用 |
| `multiplex` | N | 单连接并发 | 1 条连接排队 | 1 条连接上 N 个 stream |

关键定义：

- `serial-*` 的实际并发固定为 1，`--concurrency` 不生效；报告显示
  `effective 1`。
- `parallel-reuse` 使用 N 个线程，每个线程一个 easy handle、一条独立连接，
  不使用 H2/H3 的多路复用，从而和 HTTP/1.1 做公平的“N 条连接”对比。
- `multiplex` 使用一个 multi handle，设置
  `CURLMOPT_MAX_HOST_CONNECTIONS=1`，H2/H3 设置
  `CURLPIPE_MULTIPLEX`，所有请求共享一条连接。
- `parallel-reuse` 和 `multiplex` 的预热次数为
  `max(warmup, concurrency)`，保证每个 worker 完成首次连接。
- `serial-noreuse` 设置 `CURLOPT_FRESH_CONNECT`、
  `CURLOPT_FORBID_REUSE`，并关闭 TLS session cache，测量完整连接建立成本。

### 3.5 命令行与默认值

```bash
./build/http-perf --help
```

主要参数：

```text
--url URL
--protocol http1.1|h2|h3
--mode serial-noreuse|serial-reuse|parallel-reuse|multiplex
--requests N
--warmup N
--concurrency N
--connect-timeout-ms N
--timeout-ms N
--output-dir DIR
--proxy URL
--insecure
--cache-bust
--config FILE
--verbose
```

默认值：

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

也支持 INI：

```ini
url = https://www.taobao.com/
protocol = h2
mode = serial-reuse
requests = 30
warmup = 5
concurrency = 4
connect_timeout_ms = 5000
timeout_ms = 10000
output_dir = results
```

```bash
./build/http-perf --config configs/default.ini
```

### 3.6 指标定义

| 指标 | 定义 |
|---|---|
| QPS | 成功请求数 / 实测墙钟时间 |
| 成功率 | HTTP 2xx、`CURLE_OK`、协议匹配的请求数 / 实际尝试数 |
| 吞吐 | 成功响应总字节 / 墙钟时间（MiB/s） |
| 单请求速度 | libcurl `SPEED_DOWNLOAD_T`，报告平均值 |
| RTT/TTFB | `STARTTRANSFER_TIME - PRETRANSFER_TIME`，输出均值、p50、p90、p95、p99 |
| 总耗时 | libcurl `TOTAL_TIME`，输出均值、p50、p95、p99 |
| 连接耗时 | DNS、TCP connect、TLS/QUIC 握手时间 |
| 连接数 | 实测阶段新建连接数，以及包含预热阶段的总连接数 |
| 协议匹配率 | 实际 HTTP 版本等于指定协议的请求比例 |
| 错误分布 | curl 错误码和 HTTP 状态码聚合 |

`conn_id` 会写入每个请求的 CSV，但不同 easy handle 之间不保证全局唯一，
因此连接数汇总以 `num_connects` 为准。

### 3.7 输出文件

指定 `--output-dir` 后生成：

```text
summary-<protocol>-<mode>.csv
summary-<protocol>-<mode>.json
requests-<protocol>-<mode>.csv
```

矩阵脚本额外生成：

```text
console.txt
summary-all.csv
```

每个请求的 CSV 字段：

```text
seq,curl_code,curl_error,http_code,http_version,protocol_match,success,
dns_us,connect_us,appconnect_us,pretransfer_us,starttransfer_us,ttfb_us,
total_us,queue_us,size_download,speed_download,num_connects,conn_id,wall_us
```

### 3.8 实现细节与保护措施

- 串行模式使用 `curl_easy_perform`，同一 easy handle 持续复用连接。
- 并发连接模式使用 pthread，每个 worker 一个 easy handle，连接隔离。
- 单连接多路复用使用 `curl_multi`，显式管理完成、移除和重新入队。
- multi 事件循环使用 20 ms `curl_multi_poll` 超时，避免默认 1 s 超时在
  “新 stream 排队”时产生约 1 s 的假延迟。
- 默认关闭系统环境代理，需要时用 `--proxy` 指定。
- 并发超过 4 时输出 warning，程序上限 64。
- 连续 3 次失败，或尝试 10 次后失败率超过 50%，自动停止当前场景。
- 每个场景最多执行 `requests` 个实测请求，不会无限循环。

## 4. 测试流程

### 4.1 默认站点预检

测试前用编译好的 curl 对 `https://www.taobao.com/` 做了三种协议预检：

| 协议 | 状态 | 响应体 | 首字节 | 总耗时 |
|---|---|---:|---:|---:|
| HTTP/1.1 | 200 | 93269 B | 0.106 s | 0.187 s |
| HTTP/2 | 200 | 93269 B | 0.118 s | 0.241 s |
| HTTP/3 | 200 | 93269 B | 0.289 s | 0.341 s |

三种协议都返回 200，响应体大小一致，满足对比条件。

### 4.2 构建测试程序

```bash
cd /home/guangguang/curl/curl/http-perf
make
```

### 4.3 单场景测试

```bash
./build/http-perf \
  --url https://www.taobao.com/ \
  --protocol h3 \
  --mode multiplex \
  --requests 30 \
  --warmup 5 \
  --concurrency 4 \
  --output-dir results/example
```

### 4.4 完整矩阵

```bash
./scripts/run_matrix.sh
```

矩阵脚本的行为：

- 每个协议 × 模式启动独立进程，避免 DNS 缓存、TLS session、连接缓存互相污染
- 默认协议：`http1.1 h2 h3`
- 默认模式：`serial-noreuse serial-reuse parallel-reuse multiplex`
- 默认参数：30 次实测、5 次预热、并发 4
- 每个场景串行执行，不会叠加并发
- 自动合并生成 `summary-all.csv`

也可以自定义：

```bash
URL=https://www.taobao.com/ \
REQUESTS=30 WARMUP=5 CONCURRENCY=4 \
PROTOCOLS="http1.1 h2 h3" \
MODES="serial-noreuse serial-reuse parallel-reuse multiplex" \
OUT=results/my-run \
./scripts/run_matrix.sh
```

### 4.5 本次执行

本次共运行 3 轮完整矩阵，每轮 12 个场景：

```text
第 1 轮：results/20261127-131506/
第 2 轮：results/20261127-131600/
第 3 轮：results/20261127-131616/
```

每轮 3 协议 × 4 模式 × 35 次请求（30 实测 + 5 预热），
共约 1260 次请求。结果文档使用 3 轮中位数。

### 4.6 负载控制

- 默认并发 4；本次未使用 8/16/32 档位
- 每场景请求数固定，不做无限压测
- 失败风暴自动停止
- 公网测试仅用于协议趋势验证，不作为对目标站点的压力测试

## 5. 测试结果

### 5.1 三轮中位数汇总

| protocol | mode | QPS | QPS 范围 | MiB/s | TTFB p50 | TTFB p95 | TTFB p99 | total p50 | total p95 | 连接数(含预热) |
|---|---|---:|---|---:|---:|---:|---:|---:|---:|---:|
| http1.1 | serial-noreuse | 30.20 | 22.28-31.37 | 2.69 | 7.34 ms | 13.72 ms | 18.60 ms | 30.27 ms | 45.84 ms | 35 |
| http1.1 | serial-reuse | 54.56 | 43.50-59.17 | 4.85 | 5.89 ms | 13.20 ms | 15.21 ms | 15.84 ms | 26.32 ms | 1 |
| http1.1 | parallel-reuse | 85.18 | 60.55-150.93 | 7.58 | 6.52 ms | 13.21 ms | 32.14 ms | 21.22 ms | 74.38 ms | 4 |
| http1.1 | multiplex | 62.79 | 45.89-66.91 | 5.58 | 5.56 ms | 11.21 ms | 11.89 ms | 26.98 ms | 273.21 ms | 1 |
| h2 | serial-noreuse | 30.01 | 21.69-30.54 | 2.67 | 7.25 ms | 15.56 ms | 29.61 ms | 30.85 ms | 55.58 ms | 35 |
| h2 | serial-reuse | 58.74 | 52.76-64.77 | 5.22 | 5.79 ms | 10.57 ms | 10.61 ms | 16.34 ms | 21.97 ms | 1 |
| h2 | parallel-reuse | 67.60 | 54.40-77.74 | 6.01 | 6.24 ms | 12.72 ms | 21.54 ms | 24.30 ms | 231.24 ms | 4 |
| h2 | multiplex | 68.47 | 67.83-70.79 | 6.09 | 36.40 ms | 76.71 ms | 78.78 ms | 47.20 ms | 87.98 ms | 1 |
| h3 | serial-noreuse | 14.42 | 11.08-14.77 | 1.28 | 6.47 ms | 16.62 ms | 20.92 ms | 41.28 ms | 155.48 ms | 35 |
| h3 | serial-reuse | 62.09 | 61.85-65.26 | 5.52 | 5.63 ms | 6.42 ms | 10.01 ms | 8.65 ms | 55.16 ms | 1 |
| h3 | parallel-reuse | 75.49 | 60.52-117.62 | 6.71 | 6.73 ms | 13.02 ms | 92.70 ms | 17.66 ms | 143.02 ms | 4 |
| h3 | multiplex | 65.30 | 64.01-66.28 | 5.81 | 12.59 ms | 64.95 ms | 79.00 ms | 53.33 ms | 93.03 ms | 1 |

说明：

- `serial-noreuse` 实际并发为 1，连接数 35 = 30 次实测 + 5 次预热。
- `parallel-reuse` 每个 worker 一条连接，连接数为 4。
- `multiplex` 所有请求共享一条连接；HTTP/1.1 不支持多路复用，实际是一条
  连接排队。
- `TTFB` 是应用层首字节延迟，已排除连接建立时间；`total` 包含连接建立。

### 5.2 `serial-noreuse` 握手分解

三轮中位数：

| 协议 | connect 均值 | TLS/QUIC 均值 | 握手后 TTFB 均值 | 单请求总耗时均值 | QPS |
|---|---:|---:|---:|---:|---:|
| HTTP/1.1 | 0.36 ms | 14.22 ms | 8.64 ms | 33.08 ms | 30.20 |
| HTTP/2 | 0.34 ms | 11.88 ms | 8.69 ms | 33.28 ms | 30.01 |
| HTTP/3 | 37.64 ms | 51.56 ms | 8.12 ms | 69.32 ms | 14.42 |

注意：

- HTTP/3 的 `connect` 和 `appconnect` 时间存在重叠，不能简单相加。
- 但两者都显著高于 HTTP/1.1、HTTP/2 的 TCP+TLS 握手。
- 三种协议握手后的 TTFB 都在 8 ms 左右，说明 HTTP/3 的数据传输本身不慢。
- `serial-noreuse` 的 QPS 差异主要来自每次请求的完整握手成本。

## 6. 结论

### 6.1 不复用连接：握手成本主导

- HTTP/1.1：30.20 QPS
- HTTP/2：30.01 QPS
- HTTP/3：14.42 QPS

每次请求都重新建连，QPS 主要由握手成本决定。HTTP/3 的 QUIC 握手在当前
WSL2 网络下明显更贵，因此 QPS 最低。

### 6.2 单连接串行复用：三种协议接近

- HTTP/3：62.09 QPS
- HTTP/2：58.74 QPS
- HTTP/1.1：54.56 QPS

连接建立一次后，三种协议 TTFB 都在 5-6 ms 左右，HTTP/3 甚至略优。
这说明 HTTP/3 的问题不在数据路径，而在连接建立。

### 6.3 并发连接复用：波动较大

- HTTP/1.1：85.18 QPS
- HTTP/3：75.49 QPS
- HTTP/2：67.60 QPS

三轮 QPS 范围很宽，例如 HTTP/1.1 为 60.55-150.93，HTTP/3 为
60.52-117.62。HTTP/2 的 QPS 没有随 4 条连接明显放大，且 total p95 达到
231 ms，提示该 CDN/服务端在 HTTP/2 并发连接下存在慢请求或排队。

### 6.4 单连接多路复用：本场景优势不明显

- HTTP/2：68.47 QPS
- HTTP/3：65.30 QPS
- HTTP/1.1：62.79 QPS

本次页面约 93 KB、并发 4，服务端响应时间占比较高，单连接多路复用没有
明显超过多连接并发。HTTP/2 和 HTTP/3 的 TTFB p50 分别为 36.40 ms 和
12.59 ms，说明请求在单连接上存在排队/调度延迟；HTTP/1.1 的 total p95
达到 273 ms，高分位长尾最明显。

### 6.5 为什么“QUIC 握手更快”在本次结果中不成立

“QUIC 握手比 HTTPS 快”是理想条件下的结论：

- QUIC 完整握手理论上是 1-RTT
- TCP + TLS 1.3 完整握手理论上是 2-RTT
- QUIC 0-RTT 恢复可以进一步减少握手

但本次 `serial-noreuse` 场景下：

1. WSL2 的 UDP 路径不理想。之前预检中 Google HTTP/3 握手超时、
   Cloudflare HTTP/3 握手成功但响应中断、`quic.nginx.org` 超时，说明
   当前环境对 UDP 存在丢包或中间设备干扰。
2. QUIC 是用户态协议栈（ngtcp2 + nghttp3 + OpenSSL 3.5），每包加密、
   ACK、拥塞控制都在用户态完成，开销高于内核 TCP。
3. QUIC 握手不一定只有 1-RTT。服务器 Retry、地址验证、证书链大小、
   放大限制或丢包重传都可能增加往返。
4. 本次没有使用 0-RTT 或会话恢复，每次都是完整握手，QUIC 最大的
   恢复优势没有体现。
5. 服务端 QUIC 端点可能与 TCP/TLS 端点不同，存在不同的 CDN 节点、
   负载均衡或连接策略。
6. 实测 QUIC 握手约 50 ms，而 TCP+TLS 约 12 ms；握手后 TTFB 都在
   8 ms 左右。这进一步说明瓶颈是连接建立，不是 HTTP/3 数据传输。

### 6.6 总体结论

1. 三种协议、四种模式全部成功完成，协议识别和连接复用行为符合设计。
2. 不复用连接时，握手成本主导 QPS；HTTP/3 在当前 WSL2 + 公网 UDP
   环境下握手最慢，因此 QPS 最低。
3. 复用连接后 HTTP/3 恢复正常，`serial-reuse` 下 QPS 略高于 HTTP/2。
4. 在本次约 93 KB 页面、4 并发条件下，多路复用没有显著超过多连接并发；
   服务端响应时间、连接/流调度和公网抖动是主要影响因素。
5. 三轮 QPS 波动较大，本结果适合作为功能验证和趋势参考，不建议作为
   协议性能的最终结论。

## 7. 限制与后续建议

当前限制：

- 单 URL、单页面，响应体约 93 KB，内容动态
- 三轮公网测试，未做协议顺序随机化
- 未使用本地 h2/h3 服务作为对照
- 未启用 0-RTT 或 QUIC 会话恢复
- WSL2 的 UDP 路径和 Windows 防火墙可能影响 HTTP/3
- 未抓包分析 QUIC 重传、Retry 和握手 RTT

建议后续：

1. 增加轮次并交错协议顺序，取中位数和置信区间。
2. 使用固定大小的静态资源，降低服务端动态内容影响。
3. 增加本地 h2/h3 服务作为可控基线。
4. 测试 0-RTT、会话恢复和不同网络条件下的握手。
5. 对 p95/p99 慢请求单独分析，使用 tcpdump/qlog 观察 QUIC 重传。
6. 测试更大响应体、更多并发档位和不同 CDN/地域。

## 8. 附录

### 8.1 关键命令

```bash
# 构建 curl（完整流程见 build-docs/README.md）
cd /home/guangguang/curl/curl/build-docs
./build.sh

# 构建测试程序
cd /home/guangguang/curl/curl/http-perf
make

# 单场景
./build/http-perf \
  --url https://www.taobao.com/ \
  --protocol h3 \
  --mode serial-noreuse \
  --requests 30 \
  --warmup 5 \
  --concurrency 4 \
  --output-dir results/example

# 完整矩阵
./scripts/run_matrix.sh
```

### 8.2 结果文件

```text
http-perf/RESULTS.md
http-perf/results/20261127-131506/
http-perf/results/20261127-131600/
http-perf/results/20261127-131616/
```

`results/` 和 `build/` 是本地测试/编译生成物，已在 `.gitignore` 中忽略；
关键结果已固化在本文档和 `http-perf/RESULTS.md` 中。

### 8.3 相关文档

- [README.md](README.md)：curl 编译与基础 HTTP/2/HTTP/3 验证
- [http-perf/README.md](../http-perf/README.md)：测试程序使用说明
- [http-perf/RESULTS.md](../http-perf/RESULTS.md)：三轮中位数结果与简要分析
