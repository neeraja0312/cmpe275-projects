// Shared configuration table (N11, D14): PE 0 owns a table that an operator keeps updating; every
// other PE is a service that must always read a consistent, up-to-date copy. The same workload runs
// three ways, so the cost of each can be compared:
//   cached   one-sided validated cache: a read fetches only the 8-byte version, the table only when it changed
//   seqlock  one-sided consistent read of the whole table every time
//   rpc      the usual service way: ask PE 0 to send the table (pgx_call), no shared memory
// Every read is self-checked: all words of a snapshot must be equal (a torn read would mix generations),
// generations must never go backwards, and after the operator is done the last read must see the final
// generation. Exit status is non-zero if any check fails.
//
//   config_table --loopback 4 --mode cached      4 PEs as threads of this process (default)
//   config_table --real --mode cached            one PE per process, configured from the environment
//
// ns_per_read on the loopback measures contention between threads on one machine, not network cost; it is
// a sanity number, not a benchmark. Measure across hosts with the benchmark harness.
// Options: --bytes N (table size, multiple of 8, default 4096)   --reads N (minimum reads per service,
//          default 100000)   --updates N (default 200)   --update-us N (pause between updates, default 200)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "pgasnet/loopback.h"
#include "shmem.h"

namespace {

enum class Mode { kCached, kSeqlock, kRpc };
constexpr uint32_t kGetTable = 1;

struct Options {
  int loopback_pes = 4;
  bool real = false;
  Mode mode = Mode::kCached;
  size_t bytes = 4096;
  long reads = 100000;
  long updates = 200;
  long update_us = 200;
};

struct Table {  // what the RPC handler needs to serve the table
  void* block;
  size_t bytes;
};

std::mutex g_print;
std::atomic<int> g_failures{0};

const char* ModeName(Mode m) { return m == Mode::kCached ? "cached" : m == Mode::kSeqlock ? "seqlock" : "rpc"; }

// RPC handler: the owner reads its own table consistently and returns a copy.
int GetTable(void* ctx, const void*, size_t, void* out, size_t out_cap, size_t* out_len) {
  const Table* t = static_cast<const Table*>(ctx);
  *out_len = t->bytes;
  if (out_cap < t->bytes) return 0;  // the caller sees PGX_ERR_TRUNCATED
  return pgx_seq_read(shmem_my_pe(), t->block, out, t->bytes) == PGX_OK ? 0 : 1;
}

void Run(int pe, int npes, const Options& o) {
  const size_t words = o.bytes / sizeof(int64_t);
  // Zeroed blocks: version 0, generation 0, not finished.
  void* block = shmem_calloc(1, PGX_SEQ_HEADER + o.bytes);
  long* done = static_cast<long*>(shmem_calloc(1, sizeof(long)));
  Table table{block, o.bytes};
  pgx_register_handler(kGetTable, GetTable, &table);
  shmem_barrier_all();  // everything is allocated and registered on every PE

  std::vector<int64_t> buf(words, 0);
  if (pe == 0) {  // the operator publishes new generations
    for (long g = 1; g <= o.updates; ++g) {
      std::fill(buf.begin(), buf.end(), g);
      if (pgx_seq_write(0, block, buf.data(), o.bytes) != PGX_OK) ++g_failures;
      std::this_thread::sleep_for(std::chrono::microseconds(o.update_us));
    }
    shmem_long_atomic_set(done, 1, 0);
    {
      std::lock_guard<std::mutex> lk(g_print);
      std::printf("pe=0 operator published %ld generations of %zu bytes\n", o.updates, o.bytes);
    }
  }
  if (pe == 0 && npes > 1) {  // with services around, the operator only publishes
    shmem_barrier_all();
    return;
  }

  // A service (or the only PE): read until the operator is done, at least o.reads times.
  pgx_seq_cache cache = PGX_SEQ_CACHE_INIT;
  long reads = 0, hits = 0, changes = 0, torn = 0, backwards = 0, errors = 0;
  int64_t last = 0;
  bool finished = false;
  auto read_once = [&]() {
    pgx_err e;
    int hit = 0;
    if (o.mode == Mode::kCached) {
      e = pgx_seq_read_cached(0, block, &cache, buf.data(), o.bytes, &hit);
    } else if (o.mode == Mode::kSeqlock) {
      e = pgx_seq_read(0, block, buf.data(), o.bytes);
    } else {
      size_t len = 0;
      e = pgx_call(0, kGetTable, nullptr, 0, buf.data(), o.bytes, &len);
    }
    ++reads;
    if (e != PGX_OK) {
      ++errors;
      return;
    }
    hits += hit;
    for (size_t w = 1; w < words; ++w) torn += buf[w] != buf[0];
    backwards += buf[0] < last;
    changes += buf[0] != last;
    last = buf[0];
  };
  const auto start = std::chrono::steady_clock::now();
  while (reads < o.reads || !finished) {
    read_once();
    if ((reads & 63) == 0) finished = shmem_long_atomic_fetch(done, 0) == 1;
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / reads;
  read_once();  // the operator is done: this read must show its last generation
  const bool stale = last != o.updates;
  if (torn || backwards || errors || stale) ++g_failures;
  {
    std::lock_guard<std::mutex> lk(g_print);
    std::printf("pe=%d mode=%s bytes=%zu reads=%ld cache_hits=%ld generations_seen=%ld torn=%ld backwards=%ld "
                "errors=%ld final_generation_ok=%d ns_per_read=%.0f\n",
                pe, ModeName(o.mode), o.bytes, reads, hits, changes, torn, backwards, errors, !stale, ns);
  }
  shmem_barrier_all();  // wait for everyone before tearing down
}

bool Parse(int argc, char** argv, Options* o) {
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
    const char* v = nullptr;
    if (a == "--real") o->real = true;
    else if (a == "--loopback" && (v = next())) o->loopback_pes = std::atoi(v);
    else if (a == "--bytes" && (v = next())) o->bytes = std::strtoul(v, nullptr, 10);
    else if (a == "--reads" && (v = next())) o->reads = std::atol(v);
    else if (a == "--updates" && (v = next())) o->updates = std::atol(v);
    else if (a == "--update-us" && (v = next())) o->update_us = std::atol(v);
    else if (a == "--mode" && (v = next())) {
      const std::string m = v;
      if (m == "cached") o->mode = Mode::kCached;
      else if (m == "seqlock") o->mode = Mode::kSeqlock;
      else if (m == "rpc") o->mode = Mode::kRpc;
      else return false;
    } else {
      return false;
    }
  }
  return o->bytes >= 8 && o->bytes % 8 == 0 && o->reads > 0 && o->updates > 0 && o->update_us >= 0 &&
         o->loopback_pes >= 1;
}

}  // namespace

int main(int argc, char** argv) {
  Options o;
  if (!Parse(argc, argv, &o)) {
    std::fprintf(stderr,
                 "usage: %s [--loopback N | --real] [--mode cached|seqlock|rpc] [--bytes N (multiple of 8)] "
                 "[--reads N] [--updates N] [--update-us N]\n",
                 argv[0]);
    return 2;
  }
  pgx_set_error_mode(PGX_ERRMODE_RETURN);  // a service reports problems instead of aborting
  if (o.real) {
    shmem_init();
    if (pgx_errno() != PGX_OK) {
      std::fprintf(stderr, "shmem_init failed: %s\n", pgx_strerror(pgx_errno()));
      return 1;
    }
    Run(shmem_my_pe(), shmem_n_pes(), o);
    shmem_finalize();
  } else {
    pgx::LoopbackOptions lo;
    lo.heap_bytes = o.bytes + (size_t{1} << 20);  // the table plus room for the bookkeeping blocks
    pgx::RunLoopback(o.loopback_pes, lo, [&](int pe, pgx::LoopbackControl&) { Run(pe, o.loopback_pes, o); });
  }
  return g_failures.load() == 0 ? 0 : 1;
}
