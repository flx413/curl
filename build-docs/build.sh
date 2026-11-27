#!/usr/bin/env bash
#
# Build curl with HTTP/2 and HTTP/3 support.
# All components are built in their own source directories.
# Install artifacts are placed in each component's build/build-for-curl directory.
#
set -euo pipefail

DOCS_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
CURL_SRC=$(cd "$DOCS_DIR/.." && pwd)
LOG_DIR="$DOCS_DIR/logs"
JOBS=${JOBS:-12}

OPENSSL_SRC="$HOME/openssl/openssl-openssl-3.5.0"
OPENSSL_PREFIX="$OPENSSL_SRC/build"

NGHTTP2_SRC="$HOME/nghttp2/nghttp2-1.68.1"
NGHTTP2_PREFIX="$NGHTTP2_SRC/build-for-curl"

NGHTTP3_SRC="$HOME/ngtcp2/nghttp3"
NGHTTP3_PREFIX="$NGHTTP3_SRC/build-for-curl"

NGTCP2_SRC="$HOME/ngtcp2/ngtcp2"
NGTCP2_PREFIX="$NGTCP2_SRC/build-for-curl"

CURL_PREFIX="$CURL_SRC/build"

mkdir -p "$LOG_DIR"

echo "[1/5] OpenSSL"
cd "$OPENSSL_SRC"
./config --prefix="$OPENSSL_PREFIX" --libdir=lib \
  --openssldir="$OPENSSL_PREFIX/ssl" \
  > "$LOG_DIR/01-openssl-configure.log" 2>&1
make -j"$JOBS" > "$LOG_DIR/01-openssl-make.log" 2>&1
make install > "$LOG_DIR/01-openssl-install.log" 2>&1

echo "[2/5] nghttp3"
cd "$NGHTTP3_SRC"
autoreconf -fi > "$LOG_DIR/03-nghttp3-autoreconf.log" 2>&1
./configure --prefix="$NGHTTP3_PREFIX" --enable-lib-only \
  > "$LOG_DIR/03-nghttp3-configure.log" 2>&1
make -C lib clean > "$LOG_DIR/03-nghttp3-clean.log" 2>&1 || true
make -j"$JOBS" > "$LOG_DIR/03-nghttp3-make.log" 2>&1
make install > "$LOG_DIR/03-nghttp3-install.log" 2>&1

echo "[3/5] ngtcp2"
cd "$NGTCP2_SRC"
autoreconf -fi > "$LOG_DIR/04-ngtcp2-autoreconf.log" 2>&1
PKG_CONFIG_PATH="$OPENSSL_PREFIX/lib/pkgconfig:$NGHTTP3_PREFIX/lib/pkgconfig" \
LDFLAGS="-Wl,-rpath,$OPENSSL_PREFIX/lib -Wl,-rpath,$NGHTTP3_PREFIX/lib" \
./configure --prefix="$NGTCP2_PREFIX" --enable-lib-only --with-openssl \
  > "$LOG_DIR/04-ngtcp2-configure.log" 2>&1
make -C lib clean > "$LOG_DIR/04-ngtcp2-lib-clean.log" 2>&1 || true
make -C crypto/ossl clean > "$LOG_DIR/04-ngtcp2-ossl-clean.log" 2>&1 || true
make -j"$JOBS" > "$LOG_DIR/04-ngtcp2-make.log" 2>&1
make install > "$LOG_DIR/04-ngtcp2-install.log" 2>&1

echo "[4/5] nghttp2"
cd "$NGHTTP2_SRC"
autoreconf -fi > "$LOG_DIR/02-nghttp2-autoreconf.log" 2>&1
./configure --prefix="$NGHTTP2_PREFIX" --enable-lib-only \
  > "$LOG_DIR/02-nghttp2-configure.log" 2>&1
make -j"$JOBS" > "$LOG_DIR/02-nghttp2-make.log" 2>&1
make install > "$LOG_DIR/02-nghttp2-install.log" 2>&1

echo "[5/5] curl"
cd "$CURL_SRC"
autoreconf -fi > "$LOG_DIR/05-curl-autoreconf.log" 2>&1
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
  --without-libpsl \
  > "$LOG_DIR/05-curl-configure.log" 2>&1
make -j"$JOBS" > "$LOG_DIR/05-curl-make.log" 2>&1
make install > "$LOG_DIR/05-curl-install.log" 2>&1

echo "Build finished: $CURL_PREFIX/bin/curl"
"$CURL_PREFIX/bin/curl" -V
