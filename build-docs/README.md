# curl HTTP/2 + HTTP/3 构建与运行文档

本文档记录在 WSL2 Ubuntu 22.04 下，使用本地源码编译支持 HTTP/2、HTTP/3 的 curl
的完整流程，包括依赖编译、curl 编译、测试命令、产物位置和运行方式。

## 1. 结论

- curl 已支持 HTTP/2 和 HTTP/3
- HTTP/2 实测：`HTTP/2 200`
- HTTP/3 实测：`HTTP/3 200`
- 所有依赖均在各自源码目录原地编译，没有复制源码
- curl 运行时链接的是本次编译的 OpenSSL、nghttp2、ngtcp2、nghttp3

## 2. 源码与版本

| 组件 | 源码目录 | 分支/版本 | 安装目录 |
|---|---|---|---|
| OpenSSL | `/home/guangguang/openssl/openssl-openssl-3.5.0` | 3.5.0 | `/home/guangguang/openssl/openssl-openssl-3.5.0/build` |
| nghttp2 | `/home/guangguang/nghttp2/nghttp2-1.68.1` | 1.68.1 | `/home/guangguang/nghttp2/nghttp2-1.68.1/build-for-curl` |
| nghttp3 | `/home/guangguang/ngtcp2/nghttp3` | `release/v1.19.0` | `/home/guangguang/ngtcp2/nghttp3/build-for-curl` |
| ngtcp2 | `/home/guangguang/ngtcp2/ngtcp2` | `release/v1.26.0` | `/home/guangguang/ngtcp2/ngtcp2/build-for-curl` |
| curl | `/home/guangguang/curl/curl` | `release/curl-8_23_0` | `/home/guangguang/curl/curl/build` |

编译环境：

- WSL2，Ubuntu 22.04.2 LTS
- GCC 11.4.0
- GNU Make、autoconf、automake、libtool、pkg-config
- 12 个编译线程（`-j12`）

## 3. 关键说明

1. 所有组件都在自己的源码目录中原地编译，没有把源码复制到其他目录。
2. 原始源码内容未修改；原地编译会在源码目录生成 `Makefile`、`config.status`、
   `configdata.pm`、目标文件等构建产物，这是预期行为。
3. ngtcp2/nghttp3 未切换分支，仍使用仓库当前分支。
4. OpenSSL 3.5.0 使用新版 QUIC API，ngtcp2 对应启用的是
   `libngtcp2_crypto_ossl` 后端，而不是 quictls 后端。
5. 本机缺少 `libpsl-dev`，curl 使用 `--without-libpsl` 构建。PSL 只影响 Cookie
   公共后缀判断，不影响 HTTP/2、HTTP/3。如果系统安装了 `libpsl-dev`，可以去掉
   该选项。
6. 所有自定义安装目录都写入了 `RUNPATH`，运行时不需要设置 `LD_LIBRARY_PATH`。

## 4. 产物目录

```
/home/guangguang/openssl/openssl-openssl-3.5.0/build
    bin/  include/  lib/  ssl/

/home/guangguang/nghttp2/nghttp2-1.68.1/build-for-curl
    include/  lib/

/home/guangguang/ngtcp2/nghttp3/build-for-curl
    include/  lib/

/home/guangguang/ngtcp2/ngtcp2/build-for-curl
    include/  lib/

/home/guangguang/curl/curl/build
    bin/curl
    include/curl/
    lib/libcurl.so*  lib/pkgconfig/libcurl.pc
```

curl 可执行文件：

```bash
/home/guangguang/curl/curl/build/bin/curl
```

## 5. 编译顺序

依赖顺序：

```
OpenSSL -> nghttp3 -> ngtcp2 -> nghttp2 -> curl
```

其中 nghttp2 与 nghttp3/ngtcp2 无直接依赖，但按上述顺序执行便于统一管理。

### 5.1 公共变量

```bash
export JOBS=12

export OPENSSL_SRC=/home/guangguang/openssl/openssl-openssl-3.5.0
export OPENSSL_PREFIX=$OPENSSL_SRC/build

export NGHTTP2_SRC=/home/guangguang/nghttp2/nghttp2-1.68.1
export NGHTTP2_PREFIX=$NGHTTP2_SRC/build-for-curl

export NGHTTP3_SRC=/home/guangguang/ngtcp2/nghttp3
export NGHTTP3_PREFIX=$NGHTTP3_SRC/build-for-curl

export NGTCP2_SRC=/home/guangguang/ngtcp2/ngtcp2
export NGTCP2_PREFIX=$NGTCP2_SRC/build-for-curl

export CURL_SRC=/home/guangguang/curl/curl
export CURL_PREFIX=$CURL_SRC/build
```

### 5.2 编译 OpenSSL 3.5.0

```bash
cd "$OPENSSL_SRC"
./config --prefix="$OPENSSL_PREFIX" --libdir=lib --openssldir="$OPENSSL_PREFIX/ssl"
make -j"$JOBS"
make install
```

验证：

```bash
LD_LIBRARY_PATH="$OPENSSL_PREFIX/lib" "$OPENSSL_PREFIX/bin/openssl" version
```

### 5.3 编译 nghttp3 1.19.0

```bash
cd "$NGHTTP3_SRC"
autoreconf -fi
./configure --prefix="$NGHTTP3_PREFIX" --enable-lib-only

# 清理之前其他 TLS 后端留下的库对象，确保本次重新编译
make -C lib clean

make -j"$JOBS"
make install
```

### 5.4 编译 ngtcp2 1.26.0（OpenSSL 后端）

```bash
cd "$NGTCP2_SRC"
autoreconf -fi

PKG_CONFIG_PATH="$OPENSSL_PREFIX/lib/pkgconfig:$NGHTTP3_PREFIX/lib/pkgconfig" \
LDFLAGS="-Wl,-rpath,$OPENSSL_PREFIX/lib -Wl,-rpath,$NGHTTP3_PREFIX/lib" \
./configure --prefix="$NGTCP2_PREFIX" --enable-lib-only --with-openssl

# 清理旧的库对象，确保核心库和 OpenSSL 后端重新编译
make -C lib clean
make -C crypto/ossl clean

make -j"$JOBS"
make install
```

配置输出中应出现：

```
libngtcp2_crypto_quictls:   no
libngtcp2_crypto_ossl:      yes
OpenSSL:                    yes
```

### 5.5 编译 nghttp2 1.68.1

```bash
cd "$NGHTTP2_SRC"
autoreconf -fi
./configure --prefix="$NGHTTP2_PREFIX" --enable-lib-only
make -j"$JOBS"
make install
```

### 5.6 编译 curl 8.23.0-DEV

```bash
cd "$CURL_SRC"
autoreconf -fi

PKG_CONFIG_PATH="$OPENSSL_PREFIX/lib/pkgconfig:$NGTCP2_PREFIX/lib/pkgconfig:$NGHTTP3_PREFIX/lib/pkgconfig:$NGHTTP2_PREFIX/lib/pkgconfig" \
LDFLAGS="-Wl,-rpath,$OPENSSL_PREFIX/lib \
-Wl,-rpath,$NGHTTP3_PREFIX/lib \
-Wl,-rpath,$NGTCP2_PREFIX/lib \
-Wl,-rpath,$NGHTTP2_PREFIX/lib" \
./configure --prefix="$CURL_PREFIX" \
  --with-openssl="$OPENSSL_PREFIX" \
  --with-nghttp2="$NGHTTP2_PREFIX" \
  --with-ngtcp2="$NGTCP2_PREFIX" \
  --with-nghttp3="$NGHTTP3_PREFIX" \
  --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt \
  --without-libpsl

make -j"$JOBS"
make install
```

curl 配置输出中应包含：

```
SSL:     enabled (OpenSSL)
HTTP2:   enabled (nghttp2)
HTTP3:   enabled (ngtcp2 + nghttp3)
```

## 6. 运行与测试

### 6.1 版本检查

```bash
/home/guangguang/curl/curl/build/bin/curl -V
```

输出：

```
curl 8.23.0-DEV (x86_64-pc-linux-gnu) libcurl/8.23.0-DEV OpenSSL/3.5.0
zlib/1.2.11 zstd/1.4.8 nghttp2/1.68.1 ngtcp2/1.26.0 nghttp3/1.19.0
Release-Date: [unreleased]
Protocols: dict file ftp ftps gopher gophers http https imap imaps ipfs ipns
mqtt mqtts pop3 pop3s rtsp smtp smtps telnet tftp ws wss
Features: alt-svc AsynchDNS HSTS HTTP2 HTTP3 HTTPS-proxy IPv6 Largefile libz
SSL threadsafe UnixSockets zstd
```

### 6.2 HTTP/2 测试

```bash
/home/guangguang/curl/curl/build/bin/curl --http2 -sS -o /dev/null \
  -w 'http_code=%{http_code} http_version=%{http_version}\n' \
  https://www.cloudflare.com
```

预期输出：

```
http_code=200 http_version=2
```

### 6.3 HTTP/3 强制模式测试

```bash
/home/guangguang/curl/curl/build/bin/curl --http3-only -sS -o /dev/null \
  -w 'http_code=%{http_code} http_version=%{http_version}\n' \
  https://http3.is
```

预期输出：

```
http_code=200 http_version=3
```

### 6.4 HTTP/3 回落模式测试

```bash
/home/guangguang/curl/curl/build/bin/curl --http3 -sS -o /dev/null \
  -w 'http_code=%{http_code} http_version=%{http_version}\n' \
  https://http3.is
```

预期输出：

```
http_code=200 http_version=3
```

### 6.5 运行时依赖检查

```bash
ldd /home/guangguang/curl/curl/build/bin/curl | \
  grep -E 'ssl|crypto|nghttp|ngtcp'
```

应全部指向：

```
/home/guangguang/openssl/openssl-openssl-3.5.0/build/lib
/home/guangguang/ngtcp2/nghttp3/build-for-curl/lib
/home/guangguang/ngtcp2/ngtcp2/build-for-curl/lib
/home/guangguang/nghttp2/nghttp2-1.68.1/build-for-curl/lib
```

### 6.6 本次实测结果

```text
== HTTP/2: https://www.cloudflare.com ==
http_code=200 http_version=2 time_total=6.251685s

== HTTP/3 only: https://http3.is ==
http_code=200 http_version=3 time_total=0.465226s

== HTTP/3 fallback: https://http3.is ==
http_code=200 http_version=3 time_total=0.230995s
```

完整测试输出见 `test-output.txt`，编译日志见 `logs/`。这两个路径由构建/测试脚本
生成，已在 `.gitignore` 中忽略。

## 7. 使用方式

```bash
# 直接使用绝对路径
/home/guangguang/curl/curl/build/bin/curl --http2 https://example.com
/home/guangguang/curl/curl/build/bin/curl --http3 https://example.com
/home/guangguang/curl/curl/build/bin/curl --http3-only https://example.com

# 或临时加入 PATH
export PATH=/home/guangguang/curl/curl/build/bin:$PATH
curl -V
```

由于已写入 `RUNPATH`，不需要额外设置 `LD_LIBRARY_PATH`。

## 8. 一键脚本

- `build.sh`：按本文档顺序执行完整编译与安装，日志写入 `logs/`
- `test.sh`：执行版本检查、HTTP/2、HTTP/3 测试，输出写入 `test-output.txt`

```bash
cd /home/guangguang/curl/curl/build-docs
./build.sh
./test.sh
```

## 9. 网络环境说明

测试环境对部分公网 HTTP/3 端点的 UDP 链路不稳定，例如 `www.google.com`
解析异常、`quic.nginx.org` 握手超时、`www.cloudflare.com` 的 HTTP/3 响应可能被
网络中断。`http3.is` 可以稳定完成完整 HTTP/3 请求，因此上述现象属于当前 WSL
网络路径问题，不是编译产物问题。

## 10. HTTP/1.1、HTTP/2、HTTP/3 性能测试

基于本次编译的 libcurl，另有性能测试客户端：

```text
/home/guangguang/curl/curl/http-perf/
```

支持：

- 协议：HTTP/1.1、HTTP/2、HTTP/3
- 模式：不复用连接、单连接串行复用、N 条连接并发、单连接多路复用
- 指标：QPS、成功率、TTFB/RTT、总耗时、吞吐、连接耗时、连接数、错误分布
- 输出：控制台、CSV、JSON、每请求明细

构建与矩阵测试：

```bash
cd /home/guangguang/curl/curl/http-perf
make
./scripts/run_matrix.sh
```

完整的程序说明、测试流程、三轮结果、握手分析和结论见：

- [http-perf-test.md](http-perf-test.md)
- `http-perf/README.md`
- `http-perf/RESULTS.md`
