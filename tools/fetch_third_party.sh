#!/usr/bin/env bash
# Fetch external third-party libraries into third_party/ for Ring 3 MyOS ports.
# Run on a host with outbound internet access.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TP="$ROOT/third_party"
mkdir -p "$TP"

clone_or_note() {
    local name="$1" url="$2"
    if [ -d "$TP/$name" ]; then
        echo "[SKIP] $name already present"
    else
        echo "[CLONE] $name <- $url"
        git clone --depth 1 "$url" "$TP/$name"
    fi
}

clone_or_note "mbedtls"  "https://github.com/Mbed-TLS/mbedtls.git"
git -C "$TP/mbedtls" submodule update --init --recursive --depth 1 || true
clone_or_note "stb"      "https://github.com/nothings/stb.git"
clone_or_note "dr_libs"  "https://github.com/mackron/dr_libs.git"
clone_or_note "quickjs"  "https://github.com/bellard/quickjs.git"
clone_or_note "litehtml" "https://github.com/litehtml/litehtml.git"

echo "Done. Vendored libraries are in $TP/"
echo "Note: Do NOT link these into build/kernel.bin (4 MB stage3.asm cap); build as Ring 3 user ELFs."
