#include <new>
#include "msgq/msgq.cc"

extern "C" {
bool nondet_bool(void);
uint8_t nondet_uint8_t(void);
uint32_t nondet_uint32_t(void);
uint64_t nondet_uint64_t(void);
}

static bool cbmc_signaled_zero = false;
static uint32_t cbmc_signal_count = 0;

extern "C" int cbmc_kill_hook(pid_t pid, int sig) {
  (void)sig;
  if (pid == 0) {
    cbmc_signaled_zero = true;
  }
  cbmc_signal_count++;
  return 0;
}

long cbmc_syscall_hook(long number) {
  if (number == SYS_gettid) {
    return 42;
  }
  return 0;
}

long cbmc_syscall_hook(long number, uint32_t tid, int sig) {
  (void)sig;
  if (number == SYS_tkill) {
    if (tid == 0) {
      cbmc_signaled_zero = true;
    }
    cbmc_signal_count++;
  }
  return 0;
}

static const size_t TEST_Q_SIZE = 128;
static msgq_header_t g_hdr;
static char g_buf[TEST_Q_SIZE];

static void setup_queue(msgq_queue_t *q) {
  q->num_readers = reinterpret_cast<std::atomic<uint64_t> *>(&g_hdr.num_readers);
  q->write_pointer = reinterpret_cast<std::atomic<uint64_t> *>(&g_hdr.write_pointer);
  q->write_uid = reinterpret_cast<std::atomic<uint64_t> *>(&g_hdr.write_uid);
  for (size_t i = 0; i < NUM_READERS; i++) {
    q->read_pointers[i] = reinterpret_cast<std::atomic<uint64_t> *>(&g_hdr.read_pointers[i]);
    q->read_valids[i] = reinterpret_cast<std::atomic<uint64_t> *>(&g_hdr.read_valids[i]);
    q->read_uids[i] = reinterpret_cast<std::atomic<uint64_t> *>(&g_hdr.read_uids[i]);
  }
  q->mmap_p = NULL;
  q->data = g_buf;
  q->size = TEST_Q_SIZE;
  q->reader_id = -1;
  q->read_conflate = false;
  q->endpoint = "test";
}

// 1. ALIGN and PACK64/UNPACK64 mathematical invariants
void proof_align_and_pack64() {
  uint32_t n = nondet_uint32_t();
  __CPROVER_assume(n <= 0xFFFFFFF0U);
  size_t a = ALIGN((size_t)n);
  __CPROVER_assert((a & 7U) == 0U, "ALIGN is 8-byte aligned");
  __CPROVER_assert(a >= n && a < (size_t)n + 8U, "ALIGN is minimal 8-byte multiple >= n");

  uint32_t hi = nondet_uint32_t();
  uint32_t lo = nondet_uint32_t();
  uint64_t packed = 0;
  PACK64(packed, hi, lo);
  uint32_t hi2 = 0, lo2 = 0;
  UNPACK64(hi2, lo2, packed);
  __CPROVER_assert(hi2 == hi && lo2 == lo, "PACK64/UNPACK64 lossless roundtrip");
}

// 2. msgq_msg lifecycle: zero-size and non-zero init/data/close never leak and allow double-close
void proof_msg_lifecycle_no_leak() {
  size_t sz = nondet_uint8_t();
  __CPROVER_assume(sz <= 16U);

  msgq_msg_t m1;
  __CPROVER_assert(msgq_msg_init_size(&m1, sz) == 0, "init_size succeeds");
  __CPROVER_assert(m1.size == sz, "size matches");
  if (sz == 0U) {
    __CPROVER_assert(m1.data == NULL, "zero-size msg does not allocate");
  }
  msgq_msg_close(&m1);
  __CPROVER_assert(m1.size == 0U && m1.data == NULL, "close zeroes size and data");
  // Double-close must be safe
  msgq_msg_close(&m1);

  char src[16];
  for (size_t i = 0; i < 16U; i++) {
    src[i] = (char)nondet_uint8_t();
  }
  msgq_msg_t m2;
  __CPROVER_assert(msgq_msg_init_data(&m2, src, sz) == 0, "init_data succeeds");
  if (sz > 0U) {
    size_t idx = nondet_uint8_t();
    __CPROVER_assume(idx < sz);
    __CPROVER_assert(m2.data[idx] == src[idx], "init_data copies payload");
  }
  msgq_msg_close(&m2);
}

// 3. msgq_msg_send rejects 0-size messages and stale publishers without modifying state
void proof_send_rejects_zero_and_stale_pub() {
  msgq_queue_t pub;
  setup_queue(&pub);
  msgq_init_publisher(&pub);

  uint64_t wp_before = pub.write_pointer->load();
  msgq_msg_t empty = {0, NULL};
  int rc = msgq_msg_send(&empty, &pub);
  __CPROVER_assert(rc == -1 && errno == EINVAL, "zero-size send returns -1/EINVAL");
  __CPROVER_assert(pub.write_pointer->load() == wp_before, "zero-size send does not advance write_pointer");

  // Stale publisher UID
  *pub.write_uid = pub.write_uid_local ^ 1ULL;
  char b[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  msgq_msg_t m = {8, b};
  rc = msgq_msg_send(&m, &pub);
  __CPROVER_assert(rc == -1 && errno == EADDRINUSE, "stale publisher returns -1/EADDRINUSE");
  __CPROVER_assert(pub.write_pointer->load() == wp_before, "stale publisher does not advance write_pointer");
}

// 4a. Symbolic send + recv roundtrip across ALL aligned offsets (wraparound and non-wraparound)
void proof_send_recv_roundtrip_all_offsets() {
  msgq_queue_t pub, sub;
  setup_queue(&pub);
  setup_queue(&sub);
  msgq_init_publisher(&pub);
  msgq_init_subscriber(&sub);

  uint32_t start_off = ((uint32_t)nondet_uint8_t() & 0x0FU) * 8U;
  __CPROVER_assume(start_off <= TEST_Q_SIZE - 8U);
  uint32_t start_cyc = nondet_uint32_t();
  uint64_t wp = 0;
  PACK64(wp, start_cyc, start_off);
  *pub.write_pointer = wp;
  *sub.read_pointers[0] = wp;
  *sub.read_valids[0] = 1;

  char payload[9];
  for (size_t i = 0; i < 9U; i++) {
    payload[i] = (char)nondet_uint8_t();
  }
  msgq_msg_t out = {9U, payload};  // unaligned size exercises ALIGN(9+8)=24 and wraparound
  int sr = msgq_msg_send(&out, &pub);
  __CPROVER_assert(sr == 9, "send succeeds");
  __CPROVER_assert(sub.read_valids[0]->load() == 1ULL, "caught-up reader remains valid");
  __CPROVER_assert(msgq_msg_ready(&sub) == 1, "ready reports message available");

  msgq_msg_t in;
  int rr = msgq_msg_recv(&in, &sub);
  __CPROVER_assert(rr == 9 && in.size == 9U, "recv returns exact size");
  size_t check_idx = nondet_uint8_t();
  __CPROVER_assume(check_idx < 9U);
  __CPROVER_assert(in.data[check_idx] == payload[check_idx], "recv payload matches sent payload");
  msgq_msg_close(&in);

  __CPROVER_assert(msgq_msg_ready(&sub) == 0, "queue empty after recv");
  msgq_msg_t empty_in;
  __CPROVER_assert(msgq_msg_recv(&empty_in, &sub) == 0, "second recv returns 0");
  __CPROVER_assert(empty_in.size == 0U && empty_in.data == NULL, "empty recv zeroes msg");
}

// 4b. Symbolic send + recv roundtrip across ALL payload sizes 1..16 (both wraparound and non-wraparound)
void proof_send_recv_roundtrip_all_sizes() {
  msgq_queue_t pub, sub;
  setup_queue(&pub);
  setup_queue(&sub);
  msgq_init_publisher(&pub);
  msgq_init_subscriber(&sub);

  uint32_t start_off = nondet_bool() ? 0U : 104U;  // 0 => non-wrap, 104 => wrap for all sz in 1..16
  uint32_t start_cyc = nondet_uint32_t();
  uint64_t wp = 0;
  PACK64(wp, start_cyc, start_off);
  *pub.write_pointer = wp;
  *sub.read_pointers[0] = wp;
  *sub.read_valids[0] = 1;

  size_t sz = (size_t)(nondet_uint8_t() & 0x0FU) + 1U;  // all sizes 1..16 (aligned & unaligned)
  char payload[16];
  for (size_t i = 0; i < 16U; i++) {
    payload[i] = (char)nondet_uint8_t();
  }
  msgq_msg_t out = {sz, payload};
  __CPROVER_assert(msgq_msg_send(&out, &pub) == (int)sz, "send succeeds");
  msgq_msg_t in;
  __CPROVER_assert(msgq_msg_recv(&in, &sub) == (int)sz && in.size == sz, "recv returns exact size");
  size_t check_idx = nondet_uint8_t();
  __CPROVER_assume(check_idx < sz);
  __CPROVER_assert(in.data[check_idx] == payload[check_idx], "recv payload matches sent payload");
  msgq_msg_close(&in);
}

// 5. Symbolic wraparound invalidation across all reader offsets and cycles (regression for > vs >=)
void proof_wraparound_invalidation_all_offsets() {
  msgq_queue_t pub, sub;
  setup_queue(&pub);
  setup_queue(&sub);
  msgq_init_publisher(&pub);
  msgq_init_subscriber(&sub);

  // Force wraparound: write_pointer = 96, total_msg_size = 32 (96 + 32 + 8 = 136 >= 128)
  uint32_t w_cyc = nondet_uint32_t();
  uint32_t w_ptr = 96U;
  PACK64(*pub.write_pointer, w_cyc, w_ptr);

  uint32_t r_cyc = nondet_uint32_t();
  uint32_t r_ptr = ((uint32_t)nondet_uint8_t() & 0x0FU) * 8U;
  __CPROVER_assume(r_ptr <= TEST_Q_SIZE - 8U);
  PACK64(*sub.read_pointers[0], r_cyc, r_ptr);
  *sub.read_valids[0] = 1;

  char payload[24] = {0};
  msgq_msg_t m = {24, payload};
  __CPROVER_assert(msgq_msg_send(&m, &pub) == 24, "wraparound send succeeds");

  // Any reader from an older cycle at r_ptr >= 96 (where -1 was written) MUST be invalidated
  if (r_cyc != w_cyc && r_ptr >= w_ptr) {
    __CPROVER_assert(sub.read_valids[0]->load() == 0ULL, "older-cycle reader at/past wrap offset invalidated");
  }
  // Any reader from an older cycle inside newly written [0, 32) MUST be invalidated
  uint32_t new_w_cyc = w_cyc + 1U;
  if (r_cyc != new_w_cyc && r_ptr < 32U) {
    __CPROVER_assert(sub.read_valids[0]->load() == 0ULL, "older-cycle reader in overwritten [0, 32) invalidated");
  }
  // Caught-up reader at (w_cyc, 96) stays valid so it can observe the -1 wrap marker
  if (r_cyc == w_cyc && r_ptr == w_ptr) {
    __CPROVER_assert(sub.read_valids[0]->load() == 1ULL, "caught-up reader at wrap offset stays valid");
  }
}

// 6. Full-cycle-behind reader at read_pointer == write_pointer (regression for cycle-blind ready/recv/conflate)
void proof_ready_and_recv_full_cycle_behind() {
  msgq_queue_t pub, sub;
  setup_queue(&pub);
  setup_queue(&sub);
  msgq_init_publisher(&pub);
  msgq_init_subscriber(&sub);

  // Wraparound tag at 96 and a valid message at 0..32, 32..64, 64..96 (write_pointer = 96, cycle = 1)
  *(int64_t *)(g_buf + 96) = -1;
  *(int64_t *)(g_buf + 0) = 24;
  g_buf[8] = 0x5A;
  *(int64_t *)(g_buf + 32) = 24;
  g_buf[40] = 0x6B;
  *(int64_t *)(g_buf + 64) = 24;
  g_buf[72] = 0x7C;

  PACK64(*pub.write_pointer, 1U, 96U);
  PACK64(*sub.read_pointers[0], 0U, 96U);
  *sub.read_valids[0] = 1;

  __CPROVER_assert(msgq_msg_ready(&sub) == 1, "ready reports true when 1 full cycle behind at same offset");

  msgq_msg_t r;
  __CPROVER_assert(msgq_msg_recv(&r, &sub) == 24, "recv wraps and returns first message in cycle 1");
  __CPROVER_assert(r.data[0] == 0x5A, "recv returns exact payload of first message");
  msgq_msg_close(&r);
}

// 7. Subscriber eviction keeps num_readers <= NUM_READERS and never calls thread_signal(0)
void proof_subscriber_eviction_and_no_signal_zero() {
  cbmc_signaled_zero = false;
  msgq_queue_t pub, sub;
  setup_queue(&pub);
  setup_queue(&sub);
  msgq_init_publisher(&pub);

  uint64_t init_readers = nondet_uint8_t();
  __CPROVER_assume(init_readers <= NUM_READERS);
  *pub.num_readers = init_readers;
  // Include a zeroed UID slot to verify thread_signal(0) is never invoked
  *pub.read_uids[0] = 0;
  *pub.read_uids[1] = 1234;

  msgq_init_subscriber(&sub);
  __CPROVER_assert(sub.reader_id >= 0 && sub.reader_id < NUM_READERS, "valid reader_id assigned");
  __CPROVER_assert(pub.num_readers->load() >= 1ULL && pub.num_readers->load() <= NUM_READERS, "num_readers bounded");
  __CPROVER_assert(!cbmc_signaled_zero, "eviction never signals tid 0");

  // Sending with a zeroed UID slot also never signals tid 0
  *pub.read_uids[0] = 0;
  char b[8] = {0};
  msgq_msg_t m = {8, b};
  __CPROVER_assert(msgq_msg_send(&m, &pub) == 8, "send ok");
  __CPROVER_assert(!cbmc_signaled_zero, "send never signals tid 0");
}

// 8. msgq_all_readers_updated handles arbitrary num_readers safely and checks cycle+offset
void proof_all_readers_updated_bounds() {
  msgq_queue_t q;
  setup_queue(&q);
  msgq_init_publisher(&q);

  uint64_t nr = nondet_uint8_t();  // intentionally allows > NUM_READERS (corrupt shm)
  *q.num_readers = nr;
  *q.write_pointer = nondet_uint64_t();
  *q.read_valids[0] = nondet_bool() ? 1ULL : 0ULL;
  *q.read_pointers[0] = nondet_uint64_t();

  bool updated = msgq_all_readers_updated(&q);
  if (nr == 0U) {
    __CPROVER_assert(!updated, "0 readers never reports all updated");
  }
  if (nr >= 1U && q.read_valids[0]->load() != 0ULL && q.read_pointers[0]->load() != q.write_pointer->load()) {
    __CPROVER_assert(!updated, "lagging valid reader reports not updated");
  }
}
