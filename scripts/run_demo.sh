#!/usr/bin/env bash
set -euo pipefail

IN_FILE=${1:-demo.mp4}
OUT_DIR=${2:-./shots_demo}
PORT=${3:-12345}

mkdir -p "$OUT_DIR"

echo "== Build (Release) =="
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j

echo "== File mode =="
./build/grab_frames --in "$IN_FILE" --out "$OUT_DIR/file" --interval-ms 200 --warmup 2 --measure 10 --warmup-no-save 1

echo "== UDP stream mode =="
# start streamer in background
./build/file2udp --in "$IN_FILE" --out "udp://127.0.0.1:${PORT}?pkt_size=1316" --loop > "$OUT_DIR/streamer.log" 2>&1 &
STREAMER_PID=$!
trap 'kill $STREAMER_PID 2>/dev/null || true' EXIT

sleep 1
./build/grab_frames --in "udp://127.0.0.1:${PORT}?fifo_size=5000000&overrun_nonfatal=1" --out "$OUT_DIR/udp" --interval-ms 200 --warmup 2 --measure 10 --warmup-no-save 1

echo "Done. Output under: $OUT_DIR"
