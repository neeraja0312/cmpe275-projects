// PGAS experiments (PLAN.md 8.3): E1 put/get latency, E2 non-blocking put throughput, E3 atomics, E4 barrier,
// E5 write-to-visible time (compare with baseline.cpp), E10 one-sided operation against remote procedure.
//
//   bench_pgas --loopback 4 --exp e3            PEs as threads of this process (default: 2 PEs)
//   bench_pgas --real --scope cross-host        one PE per process, configured from the environment
//   options: --exp e1|e2|e3|e4|e5|e10|all  --out file.csv  --trials N  --warmup N  --max-ops N  --hosts a+b+c
//
// On the loopback an operation is a direct memory access on the caller's thread: those numbers are the cost of
// the library itself on one machine and say nothing about a network. Only PE 0 writes results.
#include <cstring>
#include <vector>

#include "harness.h"
#include "pgasnet/loopback.h"
#include "shmem.h"

namespace {

constexpr size_t kMaxBytes = size_t{16} << 20;
constexpr uint32_t kSum = 1, kIncrement = 2;
constexpr long kRounds = 200;  // operations per sample where all PEs must agree on the count (capped by --max-ops)

struct Options {
  bench::Settings s;
  int pes = 2;
  bool real = false;
  std::string exp = "all", scope = "co-located", hosts;
  bool Wants(const char* e) const { return exp == "all" || exp == e; }
};

struct Shared {  // symmetric blocks, the same offsets on every PE
  char* buf;     // kMaxBytes
  long* counter;
  long* flag;
  long* slots;   // one per PE
};

volatile long g_sink;  // keeps the compiler from dropping the work being timed

long Sum(const long* p, size_t words) {
  long s = 0;
  for (size_t i = 0; i < words; ++i) s += p[i];
  return s;
}

// Remote procedures for E10: the same jobs as the one-sided versions, run by the owner.
int SumHandler(void* ctx, const void* in, size_t, void* out, size_t, size_t* out_len) {
  size_t words;
  std::memcpy(&words, in, sizeof words);
  const long s = Sum(static_cast<const long*>(ctx), words);
  std::memcpy(out, &s, sizeof s);
  *out_len = sizeof s;
  return 0;
}
int IncrementHandler(void* ctx, const void*, size_t, void* out, size_t, size_t* out_len) {
  const long old = shmem_long_atomic_fetch_add(static_cast<long*>(ctx), 1, shmem_my_pe());
  std::memcpy(out, &old, sizeof old);
  *out_len = sizeof old;
  return 0;
}

// PE 0 measures one operation and records ns per operation.
template <class F>
void Measure(const Options& o, bench::Csv& csv, const char* exp, const std::string& name, size_t size, int npes, F&& op) {
  auto batch = [&](long k) {
    for (long i = 0; i < k; ++i) op();
  };
  const long ops = bench::Calibrate(o.s, batch);
  bench::Trials(o.s, ops, batch, [&](int t, double ns) { csv.Row(exp, name, size, npes, t, ops, ns / ops, "ns"); });
}

// Latency experiments in which PE 0 acts on PE 1 and everybody else only waits.
void OneSided(const Options& o, bench::Csv& csv, const Shared& m, int npes) {
  std::vector<char> local(kMaxBytes, 1);
  if (o.Wants("e1")) {
    for (size_t n = 8; n <= kMaxBytes; n *= 8) {  // 8 B ... 16 MiB
      Measure(o, csv, "E1", "put", n, npes, [&] { shmem_putmem(m.buf, local.data(), n, 1); });
      Measure(o, csv, "E1", "get", n, npes, [&] { shmem_getmem(local.data(), m.buf, n, 1); });
    }
  }
  if (o.Wants("e2")) {
    for (size_t n : {size_t{8}, size_t{4096}, size_t{65536}}) {
      for (long depth : {1, 4, 16, 64, 256}) {
        long issued = 0;
        auto batch = [&](long k) {
          for (long i = 0; i < k; ++i) {
            shmem_putmem_nbi(m.buf, local.data(), n, 1);
            if (++issued % depth == 0) shmem_quiet();
          }
          shmem_quiet();
        };
        const long ops = bench::Calibrate(o.s, batch);
        bench::Trials(o.s, ops, batch, [&](int t, double ns) {
          csv.Row("E2", "put_nbi_depth_" + std::to_string(depth), n, npes, t, ops, ns / ops, "ns");
        });
      }
    }
  }
  if (o.Wants("e3")) {
    Measure(o, csv, "E3", "fetch_add_uncontended", 8, npes, [&] { g_sink = shmem_long_atomic_fetch_add(m.counter, 1, 1); });
    Measure(o, csv, "E3", "compare_swap_uncontended", 8, npes, [&] { g_sink = shmem_long_atomic_compare_swap(m.counter, 0, 0, 1); });
  }
  if (o.Wants("e10")) {
    Measure(o, csv, "E10", "counter_atomic", 8, npes, [&] { g_sink = shmem_long_atomic_fetch_add(m.counter, 1, 1); });
    Measure(o, csv, "E10", "counter_rpc", 8, npes, [&] {
      long old = 0;
      pgx_call(1, kIncrement, nullptr, 0, &old, sizeof old, nullptr);
      g_sink = old;
    });
    // "Sum a table owned by PE 1": fetch it and add locally, or ask the owner for the 8-byte answer.
    std::vector<long> table(kMaxBytes / sizeof(long));
    for (size_t n = 8; n <= kMaxBytes; n *= 8) {
      const size_t words = n / sizeof(long);
      Measure(o, csv, "E10", "sum_get", n, npes, [&] {
        shmem_getmem(table.data(), m.buf, n, 1);
        g_sink = Sum(table.data(), words);
      });
      Measure(o, csv, "E10", "sum_rpc", n, npes, [&] {
        long s = 0;
        pgx_call(1, kSum, &words, sizeof words, &s, sizeof s, nullptr);
        g_sink = s;
      });
    }
  }
}

// Every PE increments one counter on PE 0 at once. Records each PE's own rate, so fairness is visible.
void Contended(const Options& o, bench::Csv& csv, const Shared& m, int pe, int npes) {
  const long kOps = std::min(20000L, o.s.max_ops);
  if (pe == 0) *m.counter = 0;
  shmem_barrier_all();
  for (int t = -o.s.warmup; t < o.s.trials; ++t) {
    shmem_barrier_all();
    const auto t0 = bench::Clock::now();
    for (long i = 0; i < kOps; ++i) shmem_long_atomic_fetch_add(m.counter, 1, 0);
    shmem_long_p(&m.slots[pe], static_cast<long>(bench::Ns(t0)), 0);
    shmem_barrier_all();
    if (pe == 0 && t >= 0) {
      for (int p = 0; p < npes; ++p) {
        csv.Row("E3", "fetch_add_contended_pe" + std::to_string(p), 8, npes, t, kOps,
                static_cast<double>(m.slots[p]) / kOps, "ns");
      }
    }
  }
  const long expected = static_cast<long>(o.s.warmup + o.s.trials) * kOps * npes;
  if (pe == 0 && *m.counter != expected) {
    std::fprintf(stderr, "E3: counter is %ld, expected %ld: lost updates\n", *m.counter, expected);
    std::exit(1);
  }
}

void Run(const Options& o, bench::Csv& csv, int pe, int npes) {
  Shared m;
  m.buf = static_cast<char*>(shmem_calloc(1, kMaxBytes));
  m.counter = static_cast<long*>(shmem_calloc(1, sizeof(long)));
  m.flag = static_cast<long*>(shmem_calloc(1, sizeof(long)));
  m.slots = static_cast<long*>(shmem_calloc(npes, sizeof(long)));
  pgx_register_handler(kSum, SumHandler, m.buf);
  pgx_register_handler(kIncrement, IncrementHandler, m.counter);
  shmem_barrier_all();

  if (npes > 1 && pe == 0) OneSided(o, csv, m, npes);
  shmem_barrier_all();
  if (o.Wants("e3")) Contended(o, csv, m, pe, npes);

  const long rounds = std::min(kRounds, o.s.max_ops);
  if (o.Wants("e4")) {
    shmem_barrier_all();
    bench::Trials(o.s, rounds,
                  [](long k) {
                    for (long i = 0; i < k; ++i) shmem_barrier_all();
                  },
                  [&](int t, double ns) {
                    if (pe == 0) csv.Row("E4", "barrier_all", 0, npes, t, rounds, ns / rounds, "ns");
                  });
  }

  // E5: PE 0 writes into PE 1's memory, PE 1 sees it by watching its own memory and answers the same way.
  // Half of the round trip is the time from a write to its being seen.
  if (o.Wants("e5") && npes > 1 && pe < 2) {
    long seq = 0;
    bench::Trials(o.s, rounds,
                  [&](long k) {
                    for (long i = 0; i < k; ++i) {
                      ++seq;
                      if (pe == 0) shmem_long_p(m.flag, seq, 1);
                      shmem_long_wait_until(m.flag, SHMEM_CMP_EQ, seq);
                      if (pe == 1) shmem_long_p(m.flag, seq, 0);
                    }
                  },
                  [&](int t, double ns) {
                    if (pe == 0) csv.Row("E5", "pgas_visibility", 8, npes, t, rounds, ns / rounds / 2, "ns");
                  });
  }
  shmem_barrier_all();
}

bool Parse(int argc, char** argv, Options* o) {
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--real") {
      o->real = true;
      continue;
    }
    const char* v = i + 1 < argc ? argv[++i] : nullptr;
    if (!v) return false;
    if (a == "--loopback") o->pes = std::atoi(v);
    else if (a == "--exp") o->exp = v;
    else if (a == "--scope") o->scope = v;
    else if (a == "--hosts") o->hosts = v;
    else if (!bench::CommonOption(a, v, &o->s)) return false;
  }
  bool known = o->exp == "all";
  for (const char* e : {"e1", "e2", "e3", "e4", "e5", "e10"}) known |= o->exp == e;
  return known && o->pes >= 1 && (o->scope == "co-located" || (o->real && o->scope == "cross-host"));
}

}  // namespace

int main(int argc, char** argv) {
  Options o;
  if (!Parse(argc, argv, &o)) {
    std::fprintf(stderr, "usage: %s [--loopback N | --real] [--exp e1|e2|e3|e4|e5|e10|all] [--scope co-located|cross-host] "
                         "[--hosts names] [--out file.csv] [--trials N] [--warmup N] [--max-ops N]\n", argv[0]);
    return 2;
  }
  if (o.hosts.empty()) o.hosts = bench::HostName();
  // The default error mode (abort) stays on: a benchmark must never time failing operations.
  if (o.real) {
    shmem_init();
    // Only PE 0 writes rows; the others open /dev/null so that they never touch the output file.
    {  // closed before shmem_finalize: the transport closes one descriptor twice there (HANDOFF-eval.md)
      bench::Csv csv(shmem_my_pe() == 0 ? o.s.out : "/dev/null", "network", o.scope, o.hosts);
      Run(o, csv, shmem_my_pe(), shmem_n_pes());
    }
    shmem_finalize();
  } else {
    bench::Csv csv(o.s.out, "loopback", o.scope, o.hosts);
    pgx::LoopbackOptions lo;
    lo.heap_bytes = kMaxBytes + (size_t{1} << 20);
    lo.timeout_ms = 0;  // idle PEs wait in a barrier for as long as PE 0 is measuring
    pgx::RunLoopback(o.pes, lo, [&](int pe, pgx::LoopbackControl&) { Run(o, csv, pe, o.pes); });
  }
  return 0;
}
