#!/usr/bin/env bash
#
# Verify curl HTTP/2 and HTTP/3 support.
#
set -euo pipefail

DOCS_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
CURL_SRC=$(cd "$DOCS_DIR/.." && pwd)
CURL_BIN="$CURL_SRC/build/bin/curl"
OUT="$DOCS_DIR/test-output.txt"

{
  echo "== date =="
  date '+%F %T %Z'

  echo "== curl -V =="
  "$CURL_BIN" -V

  echo
  echo "== HTTP/2: https://www.cloudflare.com =="
  "$CURL_BIN" --http2 -sS -o /dev/null --max-time 30 \
    -w 'http_code=%{http_code} http_version=%{http_version} time_total=%{time_total}s\n' \
    https://www.cloudflare.com

  echo
  echo "== HTTP/3 only: https://http3.is =="
  "$CURL_BIN" --http3-only -sS -o /dev/null --max-time 30 \
    -w 'http_code=%{http_code} http_version=%{http_version} time_total=%{time_total}s\n' \
    https://http3.is

  echo
  echo "== HTTP/3 fallback: https://http3.is =="
  "$CURL_BIN" --http3 -sS -o /dev/null --max-time 30 \
    -w 'http_code=%{http_code} http_version=%{http_version} time_total=%{time_total}s\n' \
    https://http3.is

  echo
  echo "== curl-config --prefix =="
  "$CURL_SRC/build/bin/curl-config" --prefix

  echo "== curl-config --features =="
  "$CURL_SRC/build/bin/curl-config" --features

  echo
  echo "== runtime libraries =="
  ldd "$CURL_BIN" | grep -E 'ssl|crypto|nghttp|ngtcp'
} 2>&1 | tee "$OUT"

echo "Saved: $OUT"
