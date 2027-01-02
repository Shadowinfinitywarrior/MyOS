#!/usr/bin/env bash
# Build vendored Ring 3 third-party libraries separately from build/kernel.bin
# so the 4 MB boot/stage3.asm cap is never touched.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/build/third_party"
mkdir -p "$OUT"

echo "=== 1. stb_image + dr_mp3 + dr_flac + dr_wav ==="
gcc -O2 -Wall -I"$ROOT/third_party" -c "$ROOT/third_party/myos_media_dec.c" -o "$OUT/myos_media_dec.o"
gcc -O2 -Wall "$ROOT/third_party/myos_media_test.c" "$OUT/myos_media_dec.o" -lm -o "$OUT/myos_media_test"
"$OUT/myos_media_test"

echo "=== 2. QuickJS ==="
gcc -O2 -DCONFIG_VERSION=\"myos\" -I"$ROOT/third_party/quickjs" -c "$ROOT/third_party/quickjs/quickjs.c" -o "$OUT/quickjs.o"
gcc -O2 -I"$ROOT/third_party/quickjs" -c "$ROOT/third_party/quickjs/libregexp.c" -o "$OUT/libregexp.o"
gcc -O2 -I"$ROOT/third_party/quickjs" -c "$ROOT/third_party/quickjs/libunicode.c" -o "$OUT/libunicode.o"
gcc -O2 -I"$ROOT/third_party/quickjs" -c "$ROOT/third_party/quickjs/cutils.c" -o "$OUT/cutils.o"
gcc -O2 -I"$ROOT/third_party/quickjs" -c "$ROOT/third_party/quickjs/dtoa.c" -o "$OUT/dtoa.o"
gcc -O2 -I"$ROOT/third_party" "$ROOT/third_party/myos_qjs_test.c" \
    "$OUT/quickjs.o" "$OUT/libregexp.o" "$OUT/libunicode.o" "$OUT/cutils.o" "$OUT/dtoa.o" \
    -lm -lpthread -o "$OUT/myos_qjs_test"
"$OUT/myos_qjs_test"

echo "=== 3. litehtml + gumbo ==="
cmake -S "$ROOT/third_party/litehtml" -B "$OUT/litehtml" -G Ninja -DLITEHTML_BUILD_TESTING=OFF -DBUILD_TESTING=OFF >/dev/null
cmake --build "$OUT/litehtml" -j4
echo "PASS: liblitehtml.a + libgumbo.a built"

echo "=== 4. mbedTLS ==="
if [ -f "$ROOT/third_party/mbedtls/framework/CMakeLists.txt" ]; then
    cmake -S "$ROOT/third_party/mbedtls" -B "$OUT/mbedtls" -G Ninja -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF >/dev/null
    cmake --build "$OUT/mbedtls" -j4
    echo "PASS: mbedTLS built"
else
    echo "SKIP: mbedTLS submodule missing — run: git -C third_party/mbedtls submodule update --init --recursive --depth 1"
fi
