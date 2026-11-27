#!/usr/bin/env bash
#
# Run the full protocol x mode matrix. Each cell runs in a separate process
# so DNS cache, TLS session cache and connection cache do not leak between
# scenarios.
#
set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$SCRIPT_DIR/.." && pwd)
BIN="$ROOT/build/http-perf"

URL=${URL:-https://www.taobao.com/}
REQUESTS=${REQUESTS:-30}
WARMUP=${WARMUP:-5}
CONCURRENCY=${CONCURRENCY:-4}
PROTOCOLS=${PROTOCOLS:-"http1.1 h2 h3"}
MODES=${MODES:-"serial-noreuse serial-reuse parallel-reuse multiplex"}
CACHE_BUST=${CACHE_BUST:-0}

RUN_ID=$(date +%Y%m%d-%H%M%S)
OUT=${OUT:-"$ROOT/results/$RUN_ID"}

if [ ! -x "$BIN" ]; then
  echo "binary not found: $BIN" >&2
  echo "run 'make' in $ROOT first" >&2
  exit 1
fi

if [ "$CONCURRENCY" -gt 4 ]; then
  echo "warning: concurrency=$CONCURRENCY is above the default safety limit of 4" >&2
fi

mkdir -p "$OUT"
{
  echo "run_id=$RUN_ID"
  echo "url=$URL"
  echo "requests=$REQUESTS"
  echo "warmup=$WARMUP"
  echo "concurrency=$CONCURRENCY"
  echo "protocols=$PROTOCOLS"
  echo "modes=$MODES"
  echo "cache_bust=$CACHE_BUST"
  echo "date=$(date '+%F %T %Z')"
  echo
} | tee "$OUT/console.txt"

EXTRA=()
if [ "$CACHE_BUST" = "1" ]; then
  EXTRA+=(--cache-bust)
fi

for proto in $PROTOCOLS; do
  for mode in $MODES; do
    echo "################################################################" | tee -a "$OUT/console.txt"
    echo "### $proto / $mode" | tee -a "$OUT/console.txt"
    echo "################################################################" | tee -a "$OUT/console.txt"
    "$BIN" \
      --url "$URL" \
      --protocol "$proto" \
      --mode "$mode" \
      --requests "$REQUESTS" \
      --warmup "$WARMUP" \
      --concurrency "$CONCURRENCY" \
      --output-dir "$OUT" \
      "${EXTRA[@]}" | tee -a "$OUT/console.txt"
    echo | tee -a "$OUT/console.txt"
  done
done

# Merge all summary CSVs into one file for easy comparison.
first=1
for f in "$OUT"/summary-*.csv; do
  [ -e "$f" ] || continue
  if [ "$first" -eq 1 ]; then
    cp "$f" "$OUT/summary-all.csv"
    first=0
  else
    tail -n +2 "$f" >> "$OUT/summary-all.csv"
  fi
done

echo "results: $OUT"
echo "summary: $OUT/summary-all.csv"
