#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
CBMC="${CBMC:-$(command -v cbmc || echo "$HOME/.local/bin/cbmc")}"

if [[ ! -x "$CBMC" ]]; then
  echo "error: cbmc binary not found (set CBMC=/path/to/cbmc)" >&2
  exit 1
fi

echo "CBMC: $("$CBMC" --version)"

USET="setup_queue(ptr_struct_tag(identifier=tag-msgq_queue_t)).0:26"
USET+=",msgq_init_publisher(ptr_struct_tag(identifier=tag-msgq_queue_t)).0:26"
USET+=",msgq_init_subscriber(ptr_struct_tag(identifier=tag-msgq_queue_t)).0:26"
USET+=",msgq_init_subscriber(ptr_struct_tag(identifier=tag-msgq_queue_t)).1:3"
USET+=",msgq_all_readers_updated(ptr_struct_tag(identifier=tag-msgq_queue_t)).0:26"
USET+=",proof_msg_lifecycle_no_leak().0:17"
USET+=",proof_send_recv_roundtrip_all_offsets().0:25"
USET+=",proof_send_recv_roundtrip_all_sizes().0:33"

COMMON_FLAGS=(
  --cpp11
  --bounds-check
  --pointer-check
  --memory-leak-check
  --div-by-zero-check
  --signed-overflow-check
  --undefined-shift-check
  --pointer-overflow-check
  --unwinding-assertions
  --slice-formula
  --unwindset "$USET"
  -I"${SCRIPT_DIR}/stubs"
  -I"${REPO_ROOT}"
)

PASSED=0
FAILED=0
OUT_FILE="$(mktemp)"
trap 'rm -f "$OUT_FILE"' EXIT

run_proof() {
  local func="$1"
  local unwind="$2"
  shift 2
  local t0 t1 ms
  t0=$(date +%s%3N)
  if "$CBMC" "${COMMON_FLAGS[@]}" --unwind "$unwind" "$@" --function "$func" "${SCRIPT_DIR}/proof_msgq.cc" >"$OUT_FILE" 2>&1; then
    t1=$(date +%s%3N)
    ms=$((t1 - t0))
    printf "%-48s PASS (%5d ms)\n" "$func" "$ms"
    PASSED=$((PASSED + 1))
  else
    t1=$(date +%s%3N)
    ms=$((t1 - t0))
    printf "%-48s FAIL (%5d ms)\n" "$func" "$ms"
    grep -E "FAILURE|VERIFICATION|ERROR|error" "$OUT_FILE" | head -n 20
    FAILED=$((FAILED + 1))
  fi
}

echo "== msgq ring buffer (msgq/msgq.cc) =="
run_proof proof_align_and_pack64 3
run_proof proof_msg_lifecycle_no_leak 3
run_proof proof_send_rejects_zero_and_stale_pub 3
run_proof proof_send_recv_roundtrip_all_offsets 3 --sat-solver cadical
run_proof proof_send_recv_roundtrip_all_sizes 3 --sat-solver cadical
run_proof proof_wraparound_invalidation_all_offsets 3
run_proof proof_ready_and_recv_full_cycle_behind 3
run_proof proof_subscriber_eviction_and_no_signal_zero 26
run_proof proof_all_readers_updated_bounds 3

echo ""
echo "Summary: ${PASSED} passed, ${FAILED} failed"
exit "$FAILED"
