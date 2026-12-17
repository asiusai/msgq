# CBMC formal proofs for msgq

Formal verification of the `msgq/msgq.cc` ring buffer with [CBMC](https://github.com/diffblue/cbmc) (6.11.0).

## Run

```bash
./tests/cbmc/run_cbmc.sh
```

## What is proved

Every proof compiles `msgq/msgq.cc` directly with `--bounds-check`, `--pointer-check`, `--memory-leak-check`, `--div-by-zero-check`, `--signed-overflow-check`, `--undefined-shift-check`, `--pointer-overflow-check`, and `--unwinding-assertions`:

1. `proof_align_and_pack64`: 8-byte alignment and lossless `PACK64`/`UNPACK64` roundtrip.
2. `proof_msg_lifecycle_no_leak`: zero-size and non-zero message init/close never leak memory or double-free.
3. `proof_send_rejects_zero_and_stale_pub`: 0-size sends and stale publisher UIDs fail cleanly without advancing `write_pointer`.
4. `proof_send_recv_roundtrip_symbolic`: symbolic payload size (1..32 bytes) and aligned start offset (wraparound and non-wraparound) deliver exact payload bytes with zero OOB reads/writes.
5. `proof_wraparound_invalidation_all_offsets`: older-cycle readers at or past the wraparound offset (including `read_pointer == write_pointer`) and in the overwritten prefix are always invalidated, while caught-up readers stay valid.
6. `proof_ready_and_recv_full_cycle_behind`: `msgq_msg_ready` and `msgq_msg_recv` check both offset and cycle so a reader exactly one full cycle behind wraps and reads queued messages.
7. `proof_subscriber_eviction_and_no_signal_zero`: subscriber registration keeps `num_readers <= NUM_READERS` and never calls `thread_signal(0)`.
8. `proof_all_readers_updated_bounds`: `msgq_all_readers_updated` stays in bounds even if shared memory reports `num_readers > NUM_READERS`.
