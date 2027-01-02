#!/usr/bin/env bash
# Build vendored Ring 3 media decoders (stb_image + dr_mp3 + dr_flac + dr_wav)
# separately from build/kernel.bin so the 4 MB stage3.asm cap is never touched.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/build/third_party"
mkdir -p "$OUT"

echo "[THIRD_PARTY] Compiling stb_image + dr_mp3 + dr_flac + dr_wav..."
gcc -O2 -Wall -I"$ROOT/third_party" -c "$ROOT/third_party/myos_media_dec.c" -o "$OUT/myos_media_dec.o"
gcc -O2 -Wall "$ROOT/third_party/myos_media_test.c" "$OUT/myos_media_dec.o" -lm -o "$OUT/myos_media_test"
"$OUT/myos_media_test"
ls -lh "$OUT/myos_media_dec.o"
