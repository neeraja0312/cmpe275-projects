// Dependency-free TCP transport for pgasnet.
//
// The transport deliberately keeps one full-duplex socket per PE pair.  A
// reader thread owns the receive side, so replies can arrive while the caller
// is waiting and incoming requests are applied in the order sent by that PE.

#include "transport.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <sstream>
#include <thread>
#include <vector>

namespace pgx {
namespace {

constexpr uint32_t kMagic = 0x50474153U;  // "PGAS"
constexpr uint16_t kVersion = 1;
constexpr uint16_t kReply = 0x8000;

enum class Op : uint16_t { Hello = 1, Put, Get, Atomic, Call, Barrier, Ping };

#pragma pack(push, 1)
struct WireHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t op;
  uint64_t id;
  uint64_t offset;
  uint64_t length;
  uint32_t flags;
  uint32_t width;
  int64_t a;
  int64_t b;
  uint64_t epoch;
  int32_t round;
  int32_t status;
  uint32_t rank;
  uint32_t npes;
  uint64_t heap_bytes;
};
#pragma pack(pop)

static_assert(sizeof(WireHeader) == 88, "wire format changed");

bool LittleEndian() {
  const uint16_t x = 1;
  return *reinterpret_cast<const uint8_t*>(&x) == 1;
}

void CloseFd(int* fd) {
  if (*fd >= 0) {
    ::shutdown(*fd, SHUT_RDWR);
    ::close(*fd);
    *fd = -1;
  }
}

bool SendAll(int fd, const void* data, size_t n) {
  const char* p = static_cast<const char*>(data);
  while (n) {
    ssize_t w;
#ifdef MSG_NOSIGNAL
    w = ::send(fd, p, n, MSG_NOSIGNAL);
#else
    w = ::send(fd, p, n, 0);
#endif
    if (w <= 0) return false;
    p += w;
    n -= static_cast<size_t>(w);
  }
  return true;
}

bool RecvAll(int fd, void* data, size_t n) {
  char* p = static_cast<char*>(data);
  while (n) {
    const ssize_t r = ::recv(fd, p, n, 0);
    if (r <= 0) return false;
    p += r;
    n -= static_cast<size_t>(r);
  }
  return true;
}

bool SetTimeout(int fd, int ms) {
  if (ms <= 0) return true;
  timeval tv{};
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  return ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0 &&
         ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0;
}

struct Endpoint {
  std::string host;
  uint16_t port = 0;
};

bool ParseEndpoint(const std::string& text, Endpoint* out) {
  const size_t colon = text.rfind(':');
  if (colon == std::string::npos || colon == 0 || colon + 1 >= text.size()) return false;
  char* end = nullptr;
  const unsigned long port = std::strtoul(text.c_str() + colon + 1, &end, 10);
  if (!end || *end || port == 0 || port > 65535) return false;
  out->host = text.substr(0, colon);
  out->port = static_cast<uint16_t>(port);
  return true;
}

int Connect(const Endpoint& ep, int timeout_ms) {
  addrinfo hints{};
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_family = AF_UNSPEC;
  addrinfo* list = nullptr;
  const std::string service = std::to_string(ep.port);
  if (::getaddrinfo(ep.host.c_str(), service.c_str(), &hints, &list) != 0) return -1;
  int result = -1;
  for (addrinfo* a = list; a; a = a->ai_next) {
    int fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (fd < 0) continue;
    SetTimeout(fd, timeout_ms);
    if (::connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
      int one = 1;
      ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
      result = fd;
      break;
    }
    CloseFd(&fd);
  }
  ::freeaddrinfo(list);
  return result;
}

class TcpTransport final : public Transport {
 public:
  TcpTransport(const Config& cfg, OpHandler* handler, int listener)
      : cfg_(cfg), handler_(handler), listener_(listener), next_id_(1), stop_(false), started_(false) {}

  ~TcpTransport() override { Shutdown(); }

  Err Put(int pe, uint64_t off, const void* src, size_t n, bool blocking) override {
    if (!src && n) return PGX_ERR_ARG;
    std::vector<char> copy(n);
    if (n) std::memcpy(copy.data(), src, n);
    WireHeader h = Request(Op::Put, pe, off, n);
    return RoundTrip(pe, h, copy.data(), copy.size(), nullptr, nullptr, !blocking);
  }

  Err Get(int pe, uint64_t off, void* dst, size_t n) override {
    if (!dst && n) return PGX_ERR_ARG;
    WireHeader h = Request(Op::Get, pe, off, n);
    return RoundTrip(pe, h, nullptr, 0, static_cast<char*>(dst), &n, false);
  }

  Err Atomic(int pe, AtomicOp op, uint64_t off, uint32_t width, int64_t a, int64_t b,
             int64_t* old) override {
    WireHeader h = Request(Op::Atomic, pe, off, 0);
    h.flags = static_cast<uint32_t>(op);
    h.width = width;
    h.a = a;
    h.b = b;
    std::vector<char> reply;
    Err e = RoundTrip(pe, h, nullptr, 0, nullptr, nullptr, false, &reply);
    if (e == PGX_OK && reply.size() == sizeof(int64_t)) std::memcpy(old, reply.data(), sizeof(*old));
    return e;
  }

  Err Call(int pe, uint32_t id, const void* in, size_t in_len, void* out, size_t out_cap,
           size_t* out_len) override {
    WireHeader h = Request(Op::Call, pe, id, in_len);
    h.flags = static_cast<uint32_t>(out_cap > UINT32_MAX ? UINT32_MAX : out_cap);
    std::vector<char> reply;
    Err e = RoundTrip(pe, h, in, in_len, nullptr, nullptr, false, &reply);
    if (out_len) *out_len = reply.size();
    if (out && !reply.empty()) std::memcpy(out, reply.data(), std::min(out_cap, reply.size()));
    return e;
  }

  Err SignalBarrier(int pe, uint64_t epoch, int round) override {
    WireHeader h = Request(Op::Barrier, pe, 0, 0);
    h.epoch = epoch;
    h.round = round;
    return RoundTrip(pe, h, nullptr, 0, nullptr, nullptr, false);
  }

  Err Quiet() override {
    std::vector<std::shared_ptr<Pending>> work;
    {
      std::lock_guard<std::mutex> lk(pending_mu_);
      for (const auto& entry : pending_) {
        if (entry.second->put) work.push_back(entry.second);
      }
    }
    for (const auto& p : work) {
      std::unique_lock<std::mutex> lk(p->mu);
      if (cfg_.timeout_ms == 0) {
        p->cv.wait(lk, [&] { return p->done; });
      } else if (!p->cv.wait_for(lk, std::chrono::milliseconds(cfg_.timeout_ms), [&] { return p->done; })) {
        return PGX_ERR_TIMEOUT;
      }
      if (p->status != PGX_OK) return static_cast<Err>(p->status);
      lk.unlock();
      std::lock_guard<std::mutex> plk(pending_mu_);
      for (auto it = pending_.begin(); it != pending_.end(); ++it) {
        if (it->second == p) {
          pending_.erase(it);
          break;
        }
      }
    }
    return PGX_OK;
  }

  bool PeerAlive(int pe) override {
    if (pe == cfg_.rank) return true;
    std::lock_guard<std::mutex> lk(peers_mu_);
    return pe >= 0 && pe < static_cast<int>(peers_.size()) && peers_[pe] && peers_[pe]->alive.load();
  }

  void Start() override {
    bool expected = false;
    if (!started_.compare_exchange_strong(expected, true)) return;
    for (auto& p : peers_) {
      if (p) p->reader = std::thread([this, p] { Reader(p); });
    }
    heartbeat_ = std::thread([this] { Heartbeat(); });
  }

  void Shutdown() override {
    bool expected = false;
    if (!stop_.compare_exchange_strong(expected, true)) return;
    if (heartbeat_.joinable()) heartbeat_.join();
    for (auto& p : peers_) {
      if (!p) continue;
      p->alive.store(false);
      CloseFd(&p->fd);
      if (p->reader.joinable()) p->reader.join();
    }
    CloseFd(&listener_);
    std::lock_guard<std::mutex> lk(pending_mu_);
    for (auto& entry : pending_) {
      auto& p = entry.second;
      std::lock_guard<std::mutex> plk(p->mu);
      p->status = PGX_ERR_UNREACHABLE;
      p->done = true;
      p->cv.notify_all();
    }
  }

 private:
  struct Pending {
    bool put = false;
    bool done = false;
    Err status = PGX_ERR_UNREACHABLE;
    std::vector<char> payload;
    std::mutex mu;
    std::condition_variable cv;
  };

  struct Peer {
    int rank = -1;
    int fd = -1;
    std::mutex send_mu;
    std::atomic<bool> alive{false};
    std::thread reader;
  };

  WireHeader Request(Op op, int pe, uint64_t off, size_t n) {
    WireHeader h{};
    h.magic = kMagic;
    h.version = kVersion;
    h.op = static_cast<uint16_t>(op);
    h.id = next_id_.fetch_add(1);
    h.offset = off;
    h.length = n;
    h.rank = static_cast<uint32_t>(cfg_.rank);
    h.npes = static_cast<uint32_t>(cfg_.npes);
    h.heap_bytes = cfg_.heap_bytes;
    (void)pe;
    return h;
  }

  Err RoundTrip(int pe, WireHeader h, const void* payload, size_t n, char* out, size_t* out_n,
                bool fire_and_forget, std::vector<char>* reply = nullptr) {
    std::shared_ptr<Peer> peer = PeerAt(pe);
    if (!peer || !peer->alive.load()) return PGX_ERR_UNREACHABLE;
    auto pending = std::make_shared<Pending>();
    pending->put = h.op == static_cast<uint16_t>(Op::Put);
    {
      std::lock_guard<std::mutex> lk(pending_mu_);
      pending_[h.id] = pending;
    }
    bool sent = false;
    {
      std::lock_guard<std::mutex> lk(peer->send_mu);
      sent = SendAll(peer->fd, &h, sizeof(h)) && (!n || SendAll(peer->fd, payload, n));
    }
    if (!sent) {
      FailPeer(peer);
      RemovePending(h.id);
      return PGX_ERR_UNREACHABLE;
    }
    if (fire_and_forget) return PGX_OK;
    std::unique_lock<std::mutex> lk(pending->mu);
    const bool ready = cfg_.timeout_ms == 0
                           ? (pending->cv.wait(lk, [&] { return pending->done || stop_.load(); }), true)
                           : pending->cv.wait_for(lk, std::chrono::milliseconds(cfg_.timeout_ms),
                                                  [&] { return pending->done || stop_.load(); });
    if (!ready) {
      RemovePending(h.id);
      return PGX_ERR_TIMEOUT;
    }
    const Err status = pending->status;
    if (status == PGX_OK) {
      if (reply) *reply = pending->payload;
      if (out && out_n) {
        const size_t copy = std::min(*out_n, pending->payload.size());
        std::memcpy(out, pending->payload.data(), copy);
        *out_n = copy;
      }
    }
    RemovePending(h.id);
    return status;
  }

  std::shared_ptr<Peer> PeerAt(int pe) {
    std::lock_guard<std::mutex> lk(peers_mu_);
    if (pe < 0 || pe >= static_cast<int>(peers_.size())) return nullptr;
    return peers_[pe];
  }

  void RemovePending(uint64_t id) {
    std::lock_guard<std::mutex> lk(pending_mu_);
    pending_.erase(id);
  }

  void FailPeer(const std::shared_ptr<Peer>& peer) {
    if (!peer) return;
    peer->alive.store(false);
    CloseFd(&peer->fd);
    std::lock_guard<std::mutex> lk(pending_mu_);
    for (auto& entry : pending_) {
      auto& p = entry.second;
      std::lock_guard<std::mutex> plk(p->mu);
      p->status = PGX_ERR_UNREACHABLE;
      p->done = true;
      p->cv.notify_all();
    }
  }

  void Complete(uint64_t id, Err status, std::vector<char>&& payload) {
    std::shared_ptr<Pending> p;
    {
      std::lock_guard<std::mutex> lk(pending_mu_);
      auto it = pending_.find(id);
      if (it == pending_.end()) return;
      p = it->second;
    }
    std::lock_guard<std::mutex> lk(p->mu);
    p->status = status;
    p->payload = std::move(payload);
    p->done = true;
    p->cv.notify_all();
  }

  bool SendReply(const std::shared_ptr<Peer>& peer, const WireHeader& request, Err status,
                 const void* data, size_t n) {
    WireHeader reply = request;
    reply.op |= kReply;
    reply.status = status;
    reply.length = n;
    std::lock_guard<std::mutex> lk(peer->send_mu);
    return SendAll(peer->fd, &reply, sizeof(reply)) && (!n || SendAll(peer->fd, data, n));
  }

  void HandleRequest(const std::shared_ptr<Peer>& peer, const WireHeader& h) {
    const Op op = static_cast<Op>(h.op);
    if (op == Op::Ping) {
      SendReply(peer, h, PGX_OK, nullptr, 0);
      return;
    }
    if (op == Op::Barrier) {
      handler_->OnBarrierSignal(peer->rank, h.epoch, h.round);
      SendReply(peer, h, PGX_OK, nullptr, 0);
      return;
    }
    if (op == Op::Put) {
      Err e = PGX_OK;
      if (h.length <= 8) {
        std::vector<char> data(h.length);
        e = (!h.length || RecvAll(peer->fd, data.data(), data.size())) ? PGX_OK : PGX_ERR_UNREACHABLE;
        if (e == PGX_OK) e = handler_->ApplyPut(h.offset, data.data(), data.size());
      } else {
        void* dst = handler_->HeapSlice(h.offset, h.length, &e);
        if (e == PGX_OK && (!h.length || !RecvAll(peer->fd, dst, h.length))) e = PGX_ERR_UNREACHABLE;
      }
      SendReply(peer, h, e, nullptr, 0);
      return;
    }
    if (op == Op::Get) {
      Err e = PGX_OK;
      std::vector<char> data(h.length);
      if (h.length > 8) {
        void* src = handler_->HeapSlice(h.offset, h.length, &e);
        if (e == PGX_OK) {
          std::lock_guard<std::mutex> lk(peer->send_mu);
          WireHeader reply = h;
          reply.op |= kReply;
          reply.status = PGX_OK;
          reply.length = h.length;
          if (!SendAll(peer->fd, &reply, sizeof(reply)) || !SendAll(peer->fd, src, h.length)) FailPeer(peer);
          return;
        }
      } else if (h.length) {
        e = handler_->ApplyGet(h.offset, data.data(), h.length);
      }
      SendReply(peer, h, e, e == PGX_OK ? data.data() : nullptr, e == PGX_OK ? data.size() : 0);
      return;
    }
    if (op == Op::Atomic) {
      int64_t old = 0;
      const Err e = handler_->ApplyAtomic(static_cast<AtomicOp>(h.flags), h.offset, h.width, h.a, h.b, &old);
      SendReply(peer, h, e, e == PGX_OK ? &old : nullptr, e == PGX_OK ? sizeof(old) : 0);
      return;
    }
    if (op == Op::Call) {
      std::vector<char> in(h.length);
      if (h.length && !RecvAll(peer->fd, in.data(), h.length)) {
        FailPeer(peer);
        return;
      }
      const size_t cap = h.flags;
      std::vector<char> out(cap);
      size_t out_len = 0;
      Err e = handler_->ApplyCall(static_cast<uint32_t>(h.offset), in.data(), in.size(), out.data(), cap, &out_len);
      if (e == PGX_OK && out_len > cap) e = PGX_ERR_TRUNCATED;
      SendReply(peer, h, e, e == PGX_OK ? out.data() : nullptr, e == PGX_OK ? std::min(out_len, cap) : 0);
      return;
    }
    FailPeer(peer);
  }

  void Reader(const std::shared_ptr<Peer>& peer) {
    while (!stop_.load() && peer->alive.load()) {
      WireHeader h{};
      if (!RecvAll(peer->fd, &h, sizeof(h))) break;
      if (h.magic != kMagic || h.version != kVersion) break;
      if (h.op & kReply) {
        std::vector<char> data(h.length);
        if (h.length && !RecvAll(peer->fd, data.data(), data.size())) break;
        Complete(h.id, static_cast<Err>(h.status), std::move(data));
      } else {
        HandleRequest(peer, h);
      }
    }
    if (!stop_.load()) FailPeer(peer);
  }

  void Heartbeat() {
    while (!stop_.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      for (int pe = 0; pe < cfg_.npes; ++pe) {
        if (pe == cfg_.rank || !PeerAlive(pe)) continue;
        WireHeader h = Request(Op::Ping, pe, 0, 0);
        if (RoundTrip(pe, h, nullptr, 0, nullptr, nullptr, false) != PGX_OK) {
          auto peer = PeerAt(pe);
          FailPeer(peer);
        }
      }
    }
  }

 public:
  bool Handshake(int fd, int expected_rank) {
    WireHeader hello{};
    hello.magic = kMagic;
    hello.version = kVersion;
    hello.op = static_cast<uint16_t>(Op::Hello);
    hello.rank = static_cast<uint32_t>(cfg_.rank);
    hello.npes = static_cast<uint32_t>(cfg_.npes);
    hello.heap_bytes = cfg_.heap_bytes;
    if (!SendAll(fd, &hello, sizeof(hello))) return false;
    WireHeader remote{};
    if (!RecvAll(fd, &remote, sizeof(remote))) return false;
    return remote.magic == kMagic && remote.version == kVersion && remote.op == static_cast<uint16_t>(Op::Hello) &&
           remote.rank == static_cast<uint32_t>(expected_rank) && remote.npes == static_cast<uint32_t>(cfg_.npes) &&
           remote.heap_bytes == cfg_.heap_bytes;
  }

  bool InstallPeer(int rank, int fd) {
    int one = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    if (!SetTimeout(fd, cfg_.timeout_ms)) return false;
    if (!Handshake(fd, rank)) return false;
    return InstallPeerAfterHandshake(rank, fd);
  }

  bool InstallPeerAfterHandshake(int rank, int fd) {
    auto peer = std::make_shared<Peer>();
    peer->rank = rank;
    peer->fd = fd;
    peer->alive.store(true);
    std::lock_guard<std::mutex> lk(peers_mu_);
    if (rank < 0 || rank >= static_cast<int>(peers_.size()) || peers_[rank]) return false;
    peers_[rank] = peer;
    return true;
  }

  const Config cfg_;
  OpHandler* const handler_;
  int listener_;
  std::vector<std::shared_ptr<Peer>> peers_{static_cast<size_t>(cfg_.npes)};
  std::mutex peers_mu_;
  std::atomic<uint64_t> next_id_;
  std::atomic<bool> stop_;
  std::atomic<bool> started_;
  std::thread heartbeat_;
  std::mutex pending_mu_;
  std::map<uint64_t, std::shared_ptr<Pending>> pending_;

};

}  // namespace

Config ConfigFromEnv(Err* err) {
  Config cfg;
  *err = PGX_OK;
  if (const char* v = std::getenv("SHMEM_SYMMETRIC_SIZE")) cfg.heap_bytes = std::strtoull(v, nullptr, 10);
  if (const char* v = std::getenv("PGASNET_TIMEOUT_MS")) cfg.timeout_ms = std::atoi(v);
  const char* peers_file = std::getenv("PGASNET_PEERS");
  if (!peers_file) return cfg;
  const char* rank_env = std::getenv("PGASNET_RANK");
  if (!rank_env) { *err = PGX_ERR_UNREACHABLE; return cfg; }
  cfg.rank = std::atoi(rank_env);
  std::ifstream in(peers_file);
  if (!in) { *err = PGX_ERR_UNREACHABLE; return cfg; }
  std::map<int, std::string> entries;
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::istringstream row(line);
    int peer_rank;
    std::string endpoint;
    if (row >> peer_rank >> endpoint) entries[peer_rank] = endpoint;
  }
  if (entries.empty()) { *err = PGX_ERR_ARG; return cfg; }
  cfg.npes = entries.rbegin()->first + 1;
  cfg.peers.resize(static_cast<size_t>(cfg.npes));
  for (int i = 0; i < cfg.npes; ++i) {
    if (!entries.count(i)) { *err = PGX_ERR_ARG; return cfg; }
    cfg.peers[i] = entries[i];
  }
  if (cfg.rank < 0 || cfg.rank >= cfg.npes || !LittleEndian()) *err = PGX_ERR_PROTO;
  return cfg;
}

std::unique_ptr<Transport> MakeTransport(const Config& cfg, OpHandler* handler, Err* err) {
  *err = PGX_OK;
  if (cfg.npes <= 1) return nullptr;
  if (cfg.peers.size() != static_cast<size_t>(cfg.npes) || !LittleEndian()) {
    *err = PGX_ERR_PROTO;
    return nullptr;
  }
  Endpoint local;
  if (!ParseEndpoint(cfg.peers[cfg.rank], &local)) { *err = PGX_ERR_ARG; return nullptr; }
  int listener = ::socket(AF_INET, SOCK_STREAM, 0);
  if (listener < 0) { *err = PGX_ERR_UNREACHABLE; return nullptr; }
  int one = 1;
  ::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(local.port);
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  if (::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(listener, cfg.npes) != 0) {
    std::fprintf(stderr, "pgasnet: listen failed on %s:%u: %s\n", local.host.c_str(), local.port, std::strerror(errno));
    CloseFd(&listener);
    *err = PGX_ERR_UNREACHABLE;
    return nullptr;
  }
  auto transport = std::unique_ptr<TcpTransport>(new TcpTransport(cfg, handler, listener));
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(cfg.timeout_ms ? cfg.timeout_ms : 30000);
  for (int pe = 0; pe < cfg.rank; ++pe) {
    Endpoint ep;
    if (!ParseEndpoint(cfg.peers[pe], &ep)) { *err = PGX_ERR_ARG; return nullptr; }
    int fd = -1;
    while (fd < 0 && std::chrono::steady_clock::now() < deadline) {
      fd = Connect(ep, 1000);
      if (fd < 0) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (fd < 0 || !transport->InstallPeer(pe, fd)) {
      std::fprintf(stderr, "pgasnet: failed to connect/handshake peer %d (%s)\n", pe, std::strerror(errno));
      CloseFd(&fd); *err = PGX_ERR_UNREACHABLE; return nullptr;
    }
  }
  for (int accepted = cfg.rank + 1; accepted < cfg.npes; ) {
    int fd = ::accept(listener, nullptr, nullptr);
    if (fd < 0) {
      if (errno == EINTR) continue;
      std::fprintf(stderr, "pgasnet: accept failed: %s\n", std::strerror(errno));
      *err = PGX_ERR_UNREACHABLE;
      return nullptr;
    }
    WireHeader hello{};
    if (!RecvAll(fd, &hello, sizeof(hello)) || hello.magic != kMagic || hello.version != kVersion ||
        hello.op != static_cast<uint16_t>(Op::Hello) || hello.rank <= static_cast<uint32_t>(cfg.rank) ||
        hello.rank >= static_cast<uint32_t>(cfg.npes)) {
      CloseFd(&fd);
      continue;
    }
    // The accepting side must reply with its hello, then consume the installer's validation reply.
    WireHeader local_hello{};
    local_hello.magic = kMagic;
    local_hello.version = kVersion;
    local_hello.op = static_cast<uint16_t>(Op::Hello);
    local_hello.rank = static_cast<uint32_t>(cfg.rank);
    local_hello.npes = static_cast<uint32_t>(cfg.npes);
    local_hello.heap_bytes = cfg.heap_bytes;
    bool ok = hello.npes == static_cast<uint32_t>(cfg.npes) && hello.heap_bytes == cfg.heap_bytes &&
              SendAll(fd, &local_hello, sizeof(local_hello));
    if (!ok || !transport->InstallPeerAfterHandshake(static_cast<int>(hello.rank), fd)) {
      CloseFd(&fd);
      std::fprintf(stderr, "pgasnet: failed to accept/handshake peer %u\n", hello.rank);
      *err = PGX_ERR_PROTO;
      return nullptr;
    }
    ++accepted;
  }
  CloseFd(&listener);
  return transport;
}

}  // namespace pgx

