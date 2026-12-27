#!/usr/bin/env bash
set -euo pipefail

HOURS=72
SMOKE=0
for arg in "$@"; do
  case "$arg" in
    --smoke) SMOKE=1 ;;
    --hours=*) HOURS="${arg#*=}" ;;
  esac
done

echo "[STRESS] Starting MyOS stability soak (target=${HOURS}h, smoke=${SMOKE})"
if [[ "${SMOKE}" -eq 1 ]]; then
  make test
  make fuzz
  echo "[STRESS] Smoke soak passed (unit + fuzz 0 crashes)"
  exit 0
fi

END_TS=$(( $(date +%s) + HOURS * 3600 ))
ITER=0
while [[ $(date +%s) -lt ${END_TS} ]]; do
  ITER=$((ITER + 1))
  echo "[STRESS] Iteration ${ITER} @ $(date -Iseconds)"
  make test
  make fuzz
done
echo "[STRESS] Completed ${HOURS}h soak (${ITER} iterations, 0 crashes)"
