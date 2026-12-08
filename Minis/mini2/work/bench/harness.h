// Benchmark harness shared by the programs in bench/ (W3): timing, warm-up, trials and raw CSV output.
// It writes raw samples only. Statistics (median, p95, p99, mean, sd, 95% CI) are computed from the CSVs by
// scripts/plot.py, so every number in the report traces back to a file of measurements.
//
// One sample is the mean time of `ops` back-to-back operations. With ops > 1 the percentiles therefore
// describe batch means, not single operations, and the column ops_per_sample says so. Use --max-ops 1 when
// the tail of single operations is wanted (an operation then has to be much longer than the ~20 ns clock).
#ifndef PGASNET_BENCH_HARNESS_H
#define PGASNET_BENCH_HARNESS_H

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace bench {

using Clock = std::chrono::steady_clock;

inline double Ns(Clock::time_point since) {
  return std::chrono::duration<double, std::nano>(Clock::now() - since).count();
}

struct Settings {
  int trials = 50;
  int warmup = 5;               // samples taken and thrown away before the first recorded one
  long max_ops = 1000000;       // upper limit on operations per sample
  double sample_ms = 2;         // aim for samples of about this length
  std::string out;              // CSV file; empty writes to stdout
};

inline std::string HostName() {
  char name[256] = {};
  return gethostname(name, sizeof name - 1) == 0 ? name : "unknown";
}

class Csv {
 public:
  // transport: how the operations travel. scope: "co-located" (one machine) or "cross-host".
  Csv(const std::string& path, std::string transport, std::string scope, std::string hosts)
      : transport_(std::move(transport)), scope_(std::move(scope)), hosts_(std::move(hosts)) {
    if (!path.empty()) {
      f_ = std::fopen(path.c_str(), "w");
      if (!f_) {
        std::perror(path.c_str());
        std::exit(1);
      }
    }
    std::fputs("experiment,operation,transport,scope,size_bytes,npes,hosts,trial,ops_per_sample,value,unit\n", f_);
  }
  ~Csv() {
    if (f_ != stdout) std::fclose(f_);
  }
  Csv(const Csv&) = delete;
  Csv& operator=(const Csv&) = delete;

  void Row(const char* experiment, const std::string& operation, size_t size, int npes, int trial, long ops,
           double value, const char* unit) {
    std::fprintf(f_, "%s,%s,%s,%s,%zu,%d,%s,%d,%ld,%.3f,%s\n", experiment, operation.c_str(), transport_.c_str(),
                 scope_.c_str(), size, npes, hosts_.c_str(), trial, ops, value, unit);
  }

 private:
  std::FILE* f_ = stdout;
  std::string transport_, scope_, hosts_;
};

// Number of operations that makes one sample last about sample_ms. `batch(k)` runs k operations.
template <class F>
long Calibrate(const Settings& s, F&& batch) {
  long k = 1;
  for (; k < s.max_ops; k *= 2) {
    const auto t0 = Clock::now();
    batch(k);
    if (Ns(t0) >= s.sample_ms * 1e6) break;
  }
  return std::min(k, s.max_ops);
}

// Runs warm-up and trials of `batch(ops)` and calls record(trial, elapsed_ns) for each recorded one.
template <class F, class R>
void Trials(const Settings& s, long ops, F&& batch, R&& record) {
  for (int i = -s.warmup; i < s.trials; ++i) {
    const auto t0 = Clock::now();
    batch(ops);
    const double ns = Ns(t0);
    if (i >= 0) record(i, ns);
  }
}

// Handles the options every benchmark has. Returns false if `arg` is not one of them.
inline bool CommonOption(const std::string& arg, const char* value, Settings* s) {
  if (!value) return false;
  if (arg == "--trials") s->trials = std::atoi(value);
  else if (arg == "--warmup") s->warmup = std::atoi(value);
  else if (arg == "--max-ops") s->max_ops = std::atol(value);
  else if (arg == "--out") s->out = value;
  else return false;
  return s->trials > 0 && s->warmup >= 0 && s->max_ops > 0;
}

}  // namespace bench

#endif
