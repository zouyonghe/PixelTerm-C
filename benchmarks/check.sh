#!/usr/bin/env bash
set -euo pipefail

base=${1:?Pass the baseline checkout directory}
fixtures=$(mktemp -d)
trap 'rm -rf "$fixtures"' EXIT
make -sj2 -f benchmarks/Makefile EXTRA_CFLAGS=-Werror benchmarks
make -sj2 -C "$base" -f "$PWD/benchmarks/Makefile" EXTRA_CFLAGS=-Werror benchmarks
python3 benchmarks/generate.py "$fixtures"

failed=0
compare() {
    python3 benchmarks/run.py --check --baseline "$base/bin/benchmarks/$1" -- \
        "bin/benchmarks/$1" "$2" "$3" || failed=1
}
compare image scan "$fixtures/image-fixtures/mixed"
compare image render-vivid "$fixtures/image-fixtures"
compare preview grid "$fixtures/clip-4k24.mp4"
compare video play-off "$fixtures/clip-4k24.mp4"
compare video play-vivid "$fixtures/clip-4k24.mp4"
exit "$failed"
