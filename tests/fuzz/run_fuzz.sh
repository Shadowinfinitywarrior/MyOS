#!/usr/bin/env bash

set -uo pipefail

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
BUILD_DIR="$SCRIPT_DIR/build"
CORPUS_DIR="$SCRIPT_DIR/corpus"
CLANG=${CLANG:-/usr/bin/clang}
FUZZ_TARGETS=${FUZZ_TARGETS:-elf,acpi,jbd2,ext2}
FUZZ_TIME=${FUZZ_TIME:-10}
FUZZ_SEED=${FUZZ_SEED:-1}

if ! [[ "$FUZZ_TIME" =~ ^[1-9][0-9]*$ ]]; then
    printf 'FUZZ_TIME must be a positive integer number of seconds\n' >&2
    exit 2
fi

if [[ ! -x "$CLANG" ]]; then
    printf 'clang is not executable: %s\n' "$CLANG" >&2
    exit 2
fi

if ! command -v python3 >/dev/null 2>&1; then
    printf 'python3 is required to generate the seed corpus\n' >&2
    exit 2
fi

if ! command -v timeout >/dev/null 2>&1; then
    printf 'the timeout command is required\n' >&2
    exit 2
fi

mkdir -p "$BUILD_DIR"
cd "$ROOT" || exit 2

python3 "$SCRIPT_DIR/gen_corpus.py" "$CORPUS_DIR" || exit 2

LIBSTDCXX_DIR=""
if command -v gcc >/dev/null 2>&1; then
    libstdcxx=$(gcc -print-file-name=libstdc++.so 2>/dev/null)
    if [[ "$libstdcxx" == /* && -f "$libstdcxx" ]]; then
        LIBSTDCXX_DIR=$(dirname -- "$libstdcxx")
    fi
fi
if [[ -z "$LIBSTDCXX_DIR" ]]; then
    for candidate in /usr/lib/gcc/*/*/libstdc++.so; do
        if [[ -f "$candidate" ]]; then
            LIBSTDCXX_DIR=$(dirname -- "$candidate")
            break
        fi
    done
fi

RUNNER_MODE=fallback
if [[ "${FUZZ_FORCE_FALLBACK:-0}" != 1 ]]; then
    probe_command=(
        "$CLANG" -g -O1 -fsanitize=fuzzer,address,undefined
        -fno-omit-frame-pointer
    )
    if [[ -n "$LIBSTDCXX_DIR" ]]; then
        probe_command+=(-L"$LIBSTDCXX_DIR")
    fi
    probe_command+=(-x c - -o "$BUILD_DIR/fuzzer-probe")
    if printf '%s\n' \
        '#include <stddef.h>' \
        '#include <stdint.h>' \
        'int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {' \
        '  (void)data; (void)size; return 0;' \
        '}' | "${probe_command[@]}" >"$BUILD_DIR/fuzzer-probe.log" 2>&1; then
        RUNNER_MODE=libfuzzer
    fi
    rm -f "$BUILD_DIR/fuzzer-probe"
fi

COMMON_FLAGS=(
    -g
    -O1
    -fno-omit-frame-pointer
    -ffunction-sections
    -fdata-sections
    -fno-stack-protector
    -fcf-protection=none
    -fno-sanitize-recover=undefined
)
PARSER_FLAGS=(
    -nostdinc
    -ffreestanding
    -fno-builtin
    -Iinclude
    -Ikernel
    -Ifs
    -Ilib
    -Inet
    -Idrivers
)
HOST_FLAGS=(
    -std=gnu11
    -Wall
    -Wextra
    -Werror
)
if [[ "$RUNNER_MODE" == libfuzzer ]]; then
    SANITIZER_FLAGS=(-fsanitize=fuzzer,address,undefined)
else
    SANITIZER_FLAGS=(-fsanitize=address,undefined)
fi

print_command() {
    printf '+'
    printf ' %q' "$@"
    printf '\n'
}

compile_host_object() {
    local source=$1
    local object=$2
    local log=$3
    local command=(
        "$CLANG" "${COMMON_FLAGS[@]}" "${HOST_FLAGS[@]}" "${SANITIZER_FLAGS[@]}"
        -c "$source" -o "$object"
    )

    print_command "${command[@]}"
    if ! "${command[@]}" >"$log" 2>&1; then
        cat "$log" >&2
        return 1
    fi
    return 0
}

compile_target() {
    local target=$1
    local parser_source=""
    local harness_source=""
    local parser_flags=()
    local parser_object="$BUILD_DIR/${target}_parser.o"
    local harness_object="$BUILD_DIR/${target}_harness.o"
    local output="$BUILD_DIR/${target}_fuzz"
    local log="$BUILD_DIR/${target}-build.log"

    case "$target" in
        elf)
            parser_source=kernel/elf.c
            harness_source=tests/fuzz/harness_elf.c
            ;;
        acpi)
            parser_source=kernel/acpi.c
            harness_source=tests/fuzz/harness_acpi.c
            parser_flags=(-Dstatic=)
            ;;
        jbd2)
            parser_source=fs/ext4_journal.c
            harness_source=tests/fuzz/harness_jbd2.c
            ;;
        ext2)
            parser_source=fs/ext2.c
            harness_source=tests/fuzz/harness_ext2.c
            parser_flags=(-Dstatic=)
            ;;
        *)
            return 2
            ;;
    esac

    local parser_command=(
        "$CLANG" "${COMMON_FLAGS[@]}" "${SANITIZER_FLAGS[@]}"
        "${PARSER_FLAGS[@]}" "${parser_flags[@]}"
        -c "$parser_source" -o "$parser_object"
    )
    local harness_command=(
        "$CLANG" "${COMMON_FLAGS[@]}" "${HOST_FLAGS[@]}" "${SANITIZER_FLAGS[@]}"
        -c "$harness_source" -o "$harness_object"
    )
    local link_command=(
        "$CLANG" "${COMMON_FLAGS[@]}" "${SANITIZER_FLAGS[@]}"
        -Wl,--gc-sections
    )
    if [[ -n "$LIBSTDCXX_DIR" ]]; then
        link_command+=(-L"$LIBSTDCXX_DIR")
    fi
    link_command+=(
        "$parser_object" "$harness_object" "$BUILD_DIR/fuzz_shims.o"
    )
    if [[ "$RUNNER_MODE" == fallback ]]; then
        link_command+=("$BUILD_DIR/fuzz_fallback.o")
    fi
    link_command+=(-o "$output")

    print_command "${parser_command[@]}"
    if ! "${parser_command[@]}" >"$log" 2>&1; then
        cat "$log" >&2
        return 1
    fi

    print_command "${harness_command[@]}"
    if ! "${harness_command[@]}" >>"$log" 2>&1; then
        cat "$log" >&2
        return 1
    fi

    print_command "${link_command[@]}"
    if ! "${link_command[@]}" >>"$log" 2>&1; then
        cat "$log" >&2
        return 1
    fi
    return 0
}

run_target() {
    local target=$1
    local binary="$BUILD_DIR/${target}_fuzz"
    local work_corpus="$BUILD_DIR/corpus-${target}"
    local artifact_dir="$BUILD_DIR/artifacts/${target}"
    local artifact_prefix="$artifact_dir/${target}-"
    local status=0

    rm -rf "$work_corpus"
    mkdir -p "$artifact_dir"
    rm -f "$artifact_prefix"*
    cp -R "$CORPUS_DIR/$target" "$work_corpus" || return 1

    if [[ "$RUNNER_MODE" == libfuzzer ]]; then
        timeout --signal=TERM --kill-after=5s "$((FUZZ_TIME + 30))s" \
            env ASAN_OPTIONS=abort_on_error=1:detect_leaks=0 \
                UBSAN_OPTIONS=halt_on_error=1:abort_on_error=1:print_stacktrace=1 \
                "$binary" \
                -max_total_time="$FUZZ_TIME" \
                -rss_limit_mb=4096 \
                -timeout=5 \
                -max_len=65536 \
                -seed="$FUZZ_SEED" \
                -print_final_stats=1 \
                -artifact_prefix="$artifact_prefix" \
                "$work_corpus"
        status=$?
    else
        timeout --signal=TERM --kill-after=5s "$((FUZZ_TIME + 10))s" \
            env ASAN_OPTIONS=abort_on_error=1:detect_leaks=0 \
                UBSAN_OPTIONS=halt_on_error=1:abort_on_error=1:print_stacktrace=1 \
                "$binary" "$work_corpus" "$FUZZ_TIME" "$artifact_dir"
        status=$?
    fi

    return "$status"
}

printf 'fuzz runner mode: %s\n' "$RUNNER_MODE"
printf 'fuzz flags: -g -O1 -fsanitize=%s -fno-omit-frame-pointer\n' \
    "$(IFS=,; printf '%s' "${SANITIZER_FLAGS[*]#-fsanitize=}")"

if ! compile_host_object tests/fuzz/fuzz_shims.c "$BUILD_DIR/fuzz_shims.o" \
    "$BUILD_DIR/fuzz-shims-build.log"; then
    printf 'fuzz shim build failed\n' >&2
    exit 1
fi
if [[ "$RUNNER_MODE" == fallback ]]; then
    if ! compile_host_object tests/fuzz/fuzz_fallback.c "$BUILD_DIR/fuzz_fallback.o" \
        "$BUILD_DIR/fuzz-fallback-build.log"; then
        printf 'fallback runner build failed\n' >&2
        exit 1
    fi
fi

IFS=',' read -r -a requested_targets <<<"$FUZZ_TARGETS"
overall_status=0

for target in "${requested_targets[@]}"; do
    target=${target//[[:space:]]/}
    if [[ -z "$target" ]]; then
        continue
    fi

    case "$target" in
        elf|acpi|jbd2|ext2) ;;
        *)
            printf '[%s] unknown target\n' "$target" >&2
            overall_status=1
            continue
            ;;
    esac

    printf '[%s] building\n' "$target"
    if ! compile_target "$target"; then
        printf '[%s] build failed\n' "$target" >&2
        overall_status=1
        continue
    fi

    printf '[%s] running for %s seconds\n' "$target" "$FUZZ_TIME"
    run_target "$target"
    status=$?
    if [[ $status -eq 0 ]]; then
        printf '[%s] passed\n' "$target"
    elif [[ $status -eq 124 || $status -eq 137 ]]; then
        printf '[%s] timed out\n' "$target" >&2
        overall_status=1
    else
        printf '[%s] failed with status %d\n' "$target" "$status" >&2
        overall_status=1
    fi
done

exit "$overall_status"
