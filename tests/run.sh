#!/bin/sh
# ~/workspace/code/snes-mini/tests/run.sh
# Regression: engine unit tests + attract build + frame oracle vs the
# pre-split keyframe baseline + per-tick log check/diff (two runs must
# produce identical logs). Exits non-zero on the first failure.
set -eu
cd "$(dirname "$0")/.."
BIN=/tmp/attract-oracle
LOG1=/tmp/attract-run1.csv
LOG2=/tmp/attract-run2.csv

echo "== unit tests =="
gcc -O2 -Wall -Wextra -Iengine tests/test_engine.c \
    engine/chrono_engine.c -o /tmp/test_engine
/tmp/test_engine

echo "== build attract =="
gcc -O2 -I../nativeshvc/include attract.c engine/chrono_engine.c \
    -o "$BIN" ../nativeshvc/build-vk/libnshvc.a \
    -lm -lpthread -ldl -lvulkan
echo "build EXIT:0"

echo "== frame oracle (4500 frames, lavapipe headless) =="
python3 tests/oracle.py check --bin "$BIN" --log "$LOG1"

echo "== log check =="
python3 tests/oracle.py log-check "$LOG1"

echo "== log determinism (second render, log only) =="
VK_ICD_FILENAMES=${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/lvp_icd.json} \
    "$BIN" --headless --updates 4500 --ce-log "$LOG2" --ce-log-entities
python3 tests/oracle.py log-diff "$LOG1" "$LOG2"

echo "ALL REGRESSION PASS"
