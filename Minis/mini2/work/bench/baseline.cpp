// Comparison points that use no pgasnet code (W3, W4):
//   echo        raw TCP request and reply: the latency floor of this network path
//   set/get     a central in-memory key-value server, our own model of the "put it in a cache" design (E5)
//   visibility  writer sets on the server, reader polls until it sees the value and answers the same way;
//               half of the round trip, measured the same way as bench_pgas --exp e5
// It is a measurement tool, not a product: no cache, queue or database software is involved.
//
//   baseline --serve 5555 [--bind 0.0.0.0]               the server (loopback address unless --bind is given)
//   baseline --connect HOST:5555 [--scope cross-host]    the measurements; --out, --trials, --warmup, --max-ops
//   baseline --connect HOST:5555 --role writer|reader   distributed E5 visibility run
//
// The protocol assumes both ends have the same byte order (true for arm64 and x86-64) and trusts the network:
// there is no authentication, so bind to a LAN address only on a private test network.
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "harness.h"

namespace {

enum Op : uint32_t { kEcho = 1, kSet, kGet };
struct Header {
  uint32_t op, key, len;
};
constexpr uint32_t kMaxLen = 16u << 20, kKeys = 16;
constexpr long kRounds = 200;

bool SendAll(int fd, const void* p, size_t n) {
  const char* c = static_cast<const char*>(p);
  while (n) {
    const ssize_t k = send(fd, c, n, MSG_NOSIGNAL);
    if (k < 0 && errno == EINTR) continue;
    if (k <= 0) return false;
    c += k, n -= static_cast<size_t>(k);
  }
  return true;
}
bool RecvAll(int fd, void* p, size_t n) {
  char* c = static_cast<char*>(p);
  while (n) {
    const ssize_t k = recv(fd, c, n, 0);
    if (k < 0 && errno == EINTR) continue;
    if (k <= 0) return false;
    c += k, n -= static_cast<size_t>(k);
  }
  return true;
}
// Header and payload leave in one send when small, so that a request is one segment.
bool SendMessage(int fd, const Header& h, const void* data, size_t n) {
  if (n <= 4096) {
    char frame[sizeof h + 4096];
    std::memcpy(frame, &h, sizeof h);
    if (n) std::memcpy(frame + sizeof h, data, n);
    return SendAll(fd, frame, sizeof h + n);
  }
  return SendAll(fd, &h, sizeof h) && SendAll(fd, data, n);
}

void NoDelay(int fd) {
  const int on = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
}

void Fail(const char* what) {
  std::perror(what);
  std::exit(1);
}

// ---- server: one thread per connection, one lock around the table ----

std::mutex g_mu;
std::vector<char> g_table[kKeys];

void ServeConnection(int fd) {
  std::vector<char> data;
  Header h;
  while (RecvAll(fd, &h, sizeof h)) {
    if (h.key >= kKeys || h.len > kMaxLen) break;
    data.resize(h.len);
    if (h.op != kGet && !RecvAll(fd, data.data(), h.len)) break;
    if (h.op == kSet) {
      std::lock_guard<std::mutex> lk(g_mu);
      g_table[h.key] = data;
      data.clear();
    } else if (h.op == kGet) {
      std::lock_guard<std::mutex> lk(g_mu);
      data = g_table[h.key];
    }
    const Header reply{h.op, h.key, static_cast<uint32_t>(data.size())};
    if (!SendMessage(fd, reply, data.data(), data.size())) break;
  }
  close(fd);
}

void Serve(const char* bind_addr, int port) {
  const int ls = socket(AF_INET, SOCK_STREAM, 0);
  const int on = 1;
  setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(static_cast<uint16_t>(port));
  if (inet_pton(AF_INET, bind_addr, &a.sin_addr) != 1) Fail("bad --bind address");
  if (ls < 0 || bind(ls, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || listen(ls, 16) != 0) Fail("listen");
  std::fprintf(stderr, "baseline server on %s:%d\n", bind_addr, port);
  for (;;) {
    const int fd = accept(ls, nullptr, nullptr);
    if (fd < 0) continue;
    NoDelay(fd);
    std::thread(ServeConnection, fd).detach();
  }
}

// ---- client ----

class Client {
 public:
  Client(const std::string& host, const std::string& port) {
    addrinfo hints{}, *list = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &list) != 0) Fail("cannot resolve the server");
    for (int attempt = 0; attempt < 100 && fd_ < 0; ++attempt) {  // the server may still be starting
      fd_ = socket(list->ai_family, list->ai_socktype, list->ai_protocol);
      if (connect(fd_, list->ai_addr, list->ai_addrlen) != 0) {
        close(fd_);
        fd_ = -1;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
    }
    freeaddrinfo(list);
    if (fd_ < 0) Fail("connect");
    NoDelay(fd_);
  }
  ~Client() { close(fd_); }
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;

  // Sends one request and reads the reply into `out`. For kGet, len is not sent as a payload.
  void Request(Op op, uint32_t key, const void* in, uint32_t len, std::vector<char>* out) {
    Header reply;
    if (!SendMessage(fd_, {op, key, len}, in, op == kGet ? 0 : len) || !RecvAll(fd_, &reply, sizeof reply))
      Fail("request");
    out->resize(reply.len);
    if (!RecvAll(fd_, out->data(), reply.len)) Fail("reply");
  }

 private:
  int fd_ = -1;
};

void Latency(const bench::Settings& s, bench::Csv& csv, Client& c) {
  std::vector<char> in(kMaxLen, 1), out;
  for (uint32_t n = 8; n <= kMaxLen; n *= 8) {
    for (Op op : {kEcho, kSet, kGet}) {
      const char* name = op == kEcho ? "echo" : op == kSet ? "server_set" : "server_get";
      auto batch = [&](long k) {
        for (long i = 0; i < k; ++i) c.Request(op, 0, in.data(), op == kGet ? 0 : n, &out);
      };
      if (op == kGet) c.Request(kSet, 0, in.data(), n, &out);
      const long ops = bench::Calibrate(s, batch);
      bench::Trials(s, ops, batch, [&](int t, double ns) { csv.Row("BASE", name, n, 1, t, ops, ns / ops, "ns"); });
    }
  }
}

void VisibilityRole(const bench::Settings& s, bench::Csv& csv, Client& c, bool writer) {
  const long total = (s.warmup + s.trials) * kRounds;
  auto set = [](Client& c, uint32_t key, long v) {
    std::vector<char> out;
    c.Request(kSet, key, &v, sizeof v, &out);
  };
  auto wait_for = [](Client& c, uint32_t key, long v) {
    std::vector<char> out;
    long seen = 0;
    while (seen != v) {
      c.Request(kGet, key, nullptr, 0, &out);
      if (out.size() == sizeof seen) std::memcpy(&seen, out.data(), sizeof seen);
    }
  };
  if (!writer) {
    for (long i = 1; i <= total; ++i) {
      wait_for(c, 1, i);
      set(c, 2, i);
    }
    return;
  }

  set(c, 1, 0);
  set(c, 2, 0);
  long seq = 0;
  bench::Trials(s, kRounds,
                [&](long k) {
                  for (long i = 0; i < k; ++i) {
                    set(c, 1, ++seq);
                    wait_for(c, 2, seq);
                  }
                },
                [&](int t, double ns) {
                  // Match PGAS E5: the measured writer/reader round trip is divided by two.
                  csv.Row("E5", "server_visibility", 8, 2, t, kRounds, ns / kRounds / 2, "ns");
                });
}

// Original single-client visibility mode, retained for local runs and compatibility.
void VisibilityLocal(const bench::Settings& s, bench::Csv& csv, Client& writer, const std::string& host,
                     const std::string& port) {
  const long total = (s.warmup + s.trials) * kRounds;
  auto set = [](Client& c, uint32_t key, long v) {
    std::vector<char> out;
    c.Request(kSet, key, &v, sizeof v, &out);
  };
  auto wait_for = [](Client& c, uint32_t key, long v) {
    std::vector<char> out;
    long seen = 0;
    while (seen != v) {
      c.Request(kGet, key, nullptr, 0, &out);
      if (out.size() == sizeof seen) std::memcpy(&seen, out.data(), sizeof seen);
    }
  };
  set(writer, 1, 0);
  set(writer, 2, 0);
  std::thread reader([&] {
    Client c(host, port);
    for (long i = 1; i <= total; ++i) {
      wait_for(c, 1, i);
      set(c, 2, i);
    }
  });
  long seq = 0;
  bench::Trials(s, kRounds,
                [&](long k) {
                  for (long i = 0; i < k; ++i) {
                    set(writer, 1, ++seq);
                    wait_for(writer, 2, seq);
                  }
                },
                [&](int t, double ns) { csv.Row("E5", "server_visibility", 8, 2, t, kRounds, ns / kRounds / 2, "ns"); });
  reader.join();
}

}  // namespace

int main(int argc, char** argv) {
  bench::Settings s;
  std::string bind_addr = "127.0.0.1", target, role, scope = "co-located", hosts = bench::HostName();
  int serve_port = 0;
  bool ok = argc % 2 == 1;  // every option takes a value
  for (int i = 1; ok && i + 1 < argc; i += 2) {
    const std::string a = argv[i];
    const char* v = argv[i + 1];
    if (a == "--serve") serve_port = std::atoi(v);
    else if (a == "--bind") bind_addr = v;
    else if (a == "--connect") target = v;
    else if (a == "--role") role = v;
    else if (a == "--scope") scope = v;
    else if (a == "--hosts") hosts = v;
    else ok = bench::CommonOption(a, v, &s);
  }
  const size_t colon = target.rfind(':');
  ok = ok && (scope == "co-located" || scope == "cross-host") && (role.empty() || role == "writer" || role == "reader") &&
       ((serve_port > 0) != (colon != std::string::npos));
  if (!ok) {
    std::fprintf(stderr, "usage: %s --serve PORT [--bind ADDR] | --connect HOST:PORT [--role writer|reader] "
                         "[--scope co-located|cross-host] "
                         "[--hosts names] [--out file.csv] [--trials N] [--warmup N] [--max-ops N]\n", argv[0]);
    return 2;
  }
  if (serve_port > 0) Serve(bind_addr.c_str(), serve_port);

  const std::string host = target.substr(0, colon), port = target.substr(colon + 1);
  bench::Csv csv(role == "reader" ? "/dev/null" : s.out, "tcp", scope, hosts);
  Client client(host, port);
  if (!role.empty()) {
    VisibilityRole(s, csv, client, role == "writer");
    return 0;
  }
  Latency(s, csv, client);
  // The default mode retains the original single-client visibility test.
  // Cross-host E5 uses --role writer/reader so the two endpoints are separate hosts.
  VisibilityLocal(s, csv, client, host, port);
  return 0;
}
