// Dependency-free TCP transport for pgasnet.
//
// The transport deliberately keeps one full-duplex socket per PE pair.  A
// reader thread owns the receive side, so replies can arrive while the caller
// is waiting and incoming requests are applied in the order sent by that PE.
//
// Notes on the design (see handoff/CHANGELOG-contract.md for the contract):
//  * Requests of one pair travel on one TCP stream, so they are applied in issue order.  RPC handlers
//    are started in that order but run on a worker pool, so a handler may itself call back into the PE
//    that called it (the reader thread is free to read the replies).
//  * A socket descriptor is never closed while another thread may still use it: failures only shut the
//    socket down, and Shutdown() closes it after the threads are joined.
//  * Barrier signals are one-way: no reply, no extra round trip.
//  * Failure detection: a closed socket is noticed at once; a silent peer after max(timeout, 1.5 s).

#include "transport.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <poll.h>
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
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <sstream>
#include <thread>
#include <vector>

namespace pgx {
namespace {

constexpr uint32_t kMagic = 0x50474153U;  // "PGAS"
constexpr uint16_t kVersion = 2;          // 2: barrier signals have no reply, replies carry an aux value
constexpr uint16_t kReply = 0x8000;
constexpr int kHeartbeatMs = 500;
constexpr int kMinSilenceMs = 1500;       // never call a peer dead for less silence than this
constexpr int kDefaultHandshakeMs = 30000;
constexpr size_t kCoalesceBytes = 4096;   // header + payload up to this size leave in one send()
constexpr uint64_t kMaxPayload = uint64_t{1} << 32;

enum class Op : uint16_t { Hello = 1, Put, Get, Atomic, Call, Barrier, Ping };

#pragma pack(push, 1)
struct WireHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t op;
  uint64_t id;
  uint64_t offset;
  uint64_t length;
  uint32_t flags;   // Hello: 1 = little-endian. Atomic: operation. Call: reply capacity.
  uint32_t width;   // Hello: sizeof(void*). Atomic: operand width.
  int64_t a;        // Atomic operand. Reply to Call: the handler's full output length.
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

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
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

// Header and a small payload go out in one send(): fewer system calls and no write-write-read pattern.
bool SendMsg(int fd, const WireHeader& h, const void* payload, size_t n) {
  if (!n) return SendAll(fd, &h, sizeof(h));
  if (n <= kCoalesceBytes) {
    char buf[sizeof(WireHeader) + kCoalesceBytes];
    std::memcpy(buf, &h, sizeof(h));
    std::memcpy(buf + sizeof(h), payload, n);
    return SendAll(fd, buf, sizeof(h) + n);
  }
  return SendAll(fd, &h, sizeof(h)) && SendAll(fd, payload, n);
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

// Reads and discards a payload that will not be used, so the stream stays in step.
bool Drain(int fd, uint64_t n) {
  char scratch[4096];
  while (n) {
    const size_t k = static_cast<size_t>(std::min<uint64_t>(n, sizeof(scratch)));
    if (!RecvAll(fd, scratch, k)) return false;
    n -= k;
  }
  return true;
}

// 0 means no timeout.
bool SetTimeouts(int fd, int rcv_ms, int snd_ms) {
  timeval r{}, s{};
  r.tv_sec = rcv_ms / 1000;
  r.tv_usec = (rcv_ms % 1000) * 1000;
  s.tv_sec = snd_ms / 1000;
  s.tv_usec = (snd_ms % 1000) * 1000;
  return ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &r, sizeof(r)) == 0 &&
         ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &s, sizeof(s)) == 0;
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
    SetTimeouts(fd, timeout_ms, timeout_ms);
    if (::connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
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

  // send() returns only after the kernel has copied the data, so the caller may reuse `src` at once,
  // blocking or not: no extra copy is needed to honour the contract for non-blocking puts.
  Err Put(int pe, uint64_t off, const void* src, size_t n, bool blocking) override {
    if (!src && n) return PGX_ERR_ARG;
    WireHeader h = Request(Op::Put, off, n);
    return RoundTrip(pe, h, src, n, nullptr, nullptr, !blocking);
  }

  Err Get(int pe, uint64_t off, void* dst, size_t n) override {
    if (!dst && n) return PGX_ERR_ARG;
    WireHeader h = Request(Op::Get, off, n);
    return RoundTrip(pe, h, nullptr, 0, static_cast<char*>(dst), &n, false);
  }

  Err Atomic(int pe, AtomicOp op, uint64_t off, uint32_t width, int64_t a, int64_t b,
             int64_t* old) override {
    WireHeader h = Request(Op::Atomic, off, 0);
    h.flags = static_cast<uint32_t>(op);
    h.width = width;
    h.a = a;
    h.b = b;
    Reply reply;
    Err e = RoundTrip(pe, h, nullptr, 0, nullptr, nullptr, false, &reply);
    if (e == PGX_OK && reply.payload.size() == sizeof(int64_t)) std::memcpy(old, reply.payload.data(), sizeof(*old));
    return e;
  }

  Err Call(int pe, uint32_t id, const void* in, size_t in_len, void* out, size_t out_cap,
           size_t* out_len) override {
    WireHeader h = Request(Op::Call, id, in_len);
    h.flags = static_cast<uint32_t>(out_cap > UINT32_MAX ? UINT32_MAX : out_cap);
    Reply reply;
    Err e = RoundTrip(pe, h, in, in_len, nullptr, nullptr, false, &reply);
    if (e == PGX_OK || e == PGX_ERR_TRUNCATED) {
      if (out && !reply.payload.empty()) std::memcpy(out, reply.payload.data(), std::min(out_cap, reply.payload.size()));
      if (out_len) *out_len = static_cast<size_t>(reply.aux);  // the handler's full length, even when truncated
    } else if (out_len) {
      *out_len = 0;
    }
    return e;
  }

  // One-way: TCP keeps the signal behind every earlier request to the same PE, so no acknowledgement is needed.
  Err SignalBarrier(int pe, uint64_t epoch, int round) override {
    std::shared_ptr<Peer> peer = PeerAt(pe);
    if (!peer || !peer->alive.load()) return PGX_ERR_UNREACHABLE;
    WireHeader h = Request(Op::Barrier, 0, 0);
    h.epoch = epoch;
    h.round = round;
    return Send(peer, h, nullptr, 0);
  }

  Err Quiet() override {
    std::vector<std::shared_ptr<Pending>> work;
    {
      std::lock_guard<std::mutex> lk(pending_mu_);
      for (const auto& entry : pending_) {
        if (entry.second->put) work.push_back(entry.second);
      }
    }
    Err result = PGX_OK;
    for (const auto& p : work) {
      {
        std::unique_lock<std::mutex> lk(p->mu);
        if (cfg_.timeout_ms == 0) {
          p->cv.wait(lk, [&] { return p->done; });
        } else if (!p->cv.wait_for(lk, std::chrono::milliseconds(cfg_.timeout_ms), [&] { return p->done; })) {
          return PGX_ERR_TIMEOUT;
        }
        if (p->status != PGX_OK && result == PGX_OK) result = p->status;
      }
      std::lock_guard<std::mutex> plk(pending_mu_);  // done: forget it, success or not
      for (auto it = pending_.begin(); it != pending_.end(); ++it) {
        if (it->second == p) {
          pending_.erase(it);
          break;
        }
      }
    }
    return result;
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
    FailPending(-1);  // wake everything that is waiting
    { std::lock_guard<std::mutex> lk(hb_mu_); }
    hb_cv_.notify_all();
    { std::lock_guard<std::mutex> lk(pool_mu_); }
    pool_cv_.notify_all();
    for (auto& p : peers_) {
      if (!p) continue;
      p->alive.store(false);
      const int fd = p->fd.load();
      if (fd >= 0) ::shutdown(fd, SHUT_RDWR);  // unblocks the reader; the descriptor stays valid until the join
    }
    if (heartbeat_.joinable()) heartbeat_.join();
    for (auto& p : peers_) {
      if (p && p->reader.joinable()) p->reader.join();
    }
    std::vector<std::thread> workers;
    {
      std::lock_guard<std::mutex> lk(pool_mu_);
      workers.swap(workers_);
    }
    for (auto& w : workers) w.join();
    for (auto& p : peers_) {  // nothing reads any more; senders are excluded by send_mu
      if (!p) continue;
      std::lock_guard<std::mutex> lk(p->send_mu);
      const int fd = p->fd.exchange(-1);
      if (fd >= 0) ::close(fd);
    }
    CloseFd(&listener_);
  }

 private:
  struct Pending {
    int pe = -1;  // the peer this operation waits on
    bool put = false;
    bool done = false;
    Err status = PGX_ERR_UNREACHABLE;
    int64_t aux = 0;
    std::vector<char> payload;
    std::mutex mu;
    std::condition_variable cv;
  };

  struct Reply {
    std::vector<char> payload;
    int64_t aux = 0;
  };

  struct Peer {
    int rank = -1;
    std::atomic<int> fd{-1};
    std::mutex send_mu;
    std::atomic<bool> alive{false};
    std::atomic<int64_t> last_rx{0};  // when we last heard anything from this peer
    std::thread reader;
  };

  WireHeader Request(Op op, uint64_t off, size_t n) {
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
    return h;
  }

  Err Send(const std::shared_ptr<Peer>& peer, const WireHeader& h, const void* payload, size_t n) {
    bool sent;
    {
      std::lock_guard<std::mutex> lk(peer->send_mu);
      sent = SendMsg(peer->fd.load(), h, payload, n);
    }
    if (!sent) {
      FailPeer(peer);
      return PGX_ERR_UNREACHABLE;
    }
    return PGX_OK;
  }

  Err RoundTrip(int pe, WireHeader h, const void* payload, size_t n, char* out, size_t* out_n,
                bool fire_and_forget, Reply* reply = nullptr) {
    std::shared_ptr<Peer> peer = PeerAt(pe);
    if (!peer || !peer->alive.load()) return PGX_ERR_UNREACHABLE;
    auto pending = std::make_shared<Pending>();
    pending->pe = pe;
    pending->put = h.op == static_cast<uint16_t>(Op::Put);
    {
      std::lock_guard<std::mutex> lk(pending_mu_);
      pending_[h.id] = pending;
    }
    if (Send(peer, h, payload, n) != PGX_OK) {
      RemovePending(h.id);
      return PGX_ERR_UNREACHABLE;
    }
    if (fire_and_forget) return PGX_OK;  // stays in pending_ until Quiet() collects its acknowledgement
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
    if (status == PGX_OK || status == PGX_ERR_TRUNCATED) {
      if (out && out_n) {
        const size_t copy = std::min(*out_n, pending->payload.size());
        std::memcpy(out, pending->payload.data(), copy);
        *out_n = copy;
      }
      if (reply) {
        reply->payload = std::move(pending->payload);
        reply->aux = pending->aux;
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

  // Fails the waiting operations of one peer (rank >= 0) or of all peers (rank < 0). Completed ones are left alone.
  void FailPending(int rank) {
    std::lock_guard<std::mutex> lk(pending_mu_);
    for (auto& entry : pending_) {
      auto& p = entry.second;
      if (rank >= 0 && p->pe != rank) continue;
      std::lock_guard<std::mutex> plk(p->mu);
      if (p->done) continue;
      p->status = PGX_ERR_UNREACHABLE;
      p->done = true;
      p->cv.notify_all();
    }
  }

  // Marks the peer dead and wakes whoever waits on it. The descriptor is only shut down, never closed here:
  // another thread may be using that number right now (Shutdown closes it later).
  void FailPeer(const std::shared_ptr<Peer>& peer) {
    if (!peer) return;
    peer->alive.store(false);
    const int fd = peer->fd.load();
    if (fd >= 0) ::shutdown(fd, SHUT_RDWR);
    FailPending(peer->rank);
  }

  void Complete(uint64_t id, Err status, std::vector<char>&& payload, int64_t aux) {
    std::shared_ptr<Pending> p;
    {
      std::lock_guard<std::mutex> lk(pending_mu_);
      auto it = pending_.find(id);
      if (it == pending_.end()) return;
      p = it->second;
    }
    std::lock_guard<std::mutex> lk(p->mu);
    if (p->done) return;
    p->status = status;
    p->payload = std::move(payload);
    p->aux = aux;
    p->done = true;
    p->cv.notify_all();
  }

  bool SendReply(const std::shared_ptr<Peer>& peer, const WireHeader& request, Err status,
                 const void* data, size_t n, int64_t aux = 0) {
    WireHeader reply = request;
    reply.op |= kReply;
    reply.status = status;
    reply.length = n;
    reply.a = aux;
    std::lock_guard<std::mutex> lk(peer->send_mu);
    return SendMsg(peer->fd.load(), reply, data, n);
  }

  // Applies one request. Returns false if the stream is broken and the reader must stop.
  bool HandleRequest(const std::shared_ptr<Peer>& peer, const WireHeader& h) {
    const Op op = static_cast<Op>(h.op);
    const int fd = peer->fd.load();
    if (op == Op::Ping) {
      SendReply(peer, h, PGX_OK, nullptr, 0);
      return true;
    }
    if (op == Op::Barrier) {
      handler_->OnBarrierSignal(peer->rank, h.epoch, h.round);  // one-way: no reply
      return true;
    }
    if (op == Op::Put) {
      Err e = PGX_OK;
      if (h.length <= 8) {
        std::vector<char> data(h.length);
        if (h.length && !RecvAll(fd, data.data(), data.size())) return false;
        e = handler_->ApplyPut(h.offset, data.data(), data.size());
      } else {
        void* dst = handler_->HeapSlice(h.offset, h.length, &e);
        if (e == PGX_OK) {
          if (!RecvAll(fd, dst, h.length)) return false;
        } else if (!Drain(fd, h.length)) {  // keep the stream in step even when the target refuses the put
          return false;
        }
      }
      SendReply(peer, h, e, nullptr, 0);
      return true;
    }
    if (op == Op::Get) {
      if (h.length <= kCoalesceBytes) {  // small: copy out and answer in one send
        std::vector<char> data(h.length);
        Err e = h.length ? handler_->ApplyGet(h.offset, data.data(), h.length) : PGX_OK;
        SendReply(peer, h, e, e == PGX_OK ? data.data() : nullptr, e == PGX_OK ? data.size() : 0);
        return true;
      }
      // Large: stream straight from the heap on a worker. If the reader thread did this send itself, two PEs
      // fetching large blocks from each other would both block in send() with nobody reading: a deadlock.
      Dispatch([this, peer, h] {
        Err e = PGX_OK;
        void* src = handler_->HeapSlice(h.offset, h.length, &e);
        if (e != PGX_OK) {
          SendReply(peer, h, e, nullptr, 0);
          return;
        }
        WireHeader reply = h;
        reply.op |= kReply;
        reply.status = PGX_OK;
        reply.length = h.length;
        bool sent;
        {
          std::lock_guard<std::mutex> lk(peer->send_mu);
          const int fd = peer->fd.load();
          sent = SendAll(fd, &reply, sizeof(reply)) && SendAll(fd, src, h.length);
        }
        if (!sent) FailPeer(peer);
      });
      return true;
    }
    if (op == Op::Atomic) {
      int64_t old = 0;
      const Err e = handler_->ApplyAtomic(static_cast<AtomicOp>(h.flags), h.offset, h.width, h.a, h.b, &old);
      SendReply(peer, h, e, e == PGX_OK ? &old : nullptr, e == PGX_OK ? sizeof(old) : 0);
      return true;
    }
    if (op == Op::Call) {
      if (h.length > kMaxPayload) return false;
      std::vector<char> in(h.length);
      if (h.length && !RecvAll(fd, in.data(), h.length)) return false;
      // The call starts in request order but runs on a worker, so a handler that calls back into the PE that
      // called it does not block the reader thread that has to read its replies.
      Dispatch([this, peer, h, in = std::move(in)]() mutable {
        const size_t cap = h.flags;
        std::vector<char> out(cap);
        size_t out_len = 0;
        Err e = handler_->ApplyCall(static_cast<uint32_t>(h.offset), in.data(), in.size(), out.data(), cap, &out_len);
        if (e == PGX_OK && out_len > cap) e = PGX_ERR_TRUNCATED;
        const bool has_output = e == PGX_OK || e == PGX_ERR_TRUNCATED;
        // The reply carries at most `cap` bytes plus the full length the handler wanted to return.
        if (!SendReply(peer, h, e, has_output ? out.data() : nullptr, has_output ? std::min(out_len, cap) : 0,
                       static_cast<int64_t>(out_len))) {
          FailPeer(peer);
        }
      });
      return true;
    }
    return false;  // unknown request: the stream cannot be trusted any more
  }

  void Reader(const std::shared_ptr<Peer>& peer) {
    while (!stop_.load() && peer->alive.load()) {
      WireHeader h{};
      if (!RecvAll(peer->fd.load(), &h, sizeof(h))) break;
      peer->last_rx.store(NowMs());
      if (h.magic != kMagic || h.version != kVersion) break;
      if (h.op & kReply) {
        if (h.length > kMaxPayload) break;
        std::vector<char> data(h.length);
        if (h.length && !RecvAll(peer->fd.load(), data.data(), data.size())) break;
        Complete(h.id, static_cast<Err>(h.status), std::move(data), h.a);
      } else if (!HandleRequest(peer, h)) {
        break;
      }
    }
    if (!stop_.load()) FailPeer(peer);
  }

  // Sends a ping to every live peer twice a second and declares a peer dead after a long silence. A closed
  // socket never waits for this: the reader sees it at once.
  void Heartbeat() {
    std::unique_lock<std::mutex> lk(hb_mu_);
    while (!stop_.load()) {
      if (hb_cv_.wait_for(lk, std::chrono::milliseconds(kHeartbeatMs), [&] { return stop_.load(); })) break;
      lk.unlock();
      const int64_t limit = cfg_.timeout_ms ? std::max(cfg_.timeout_ms, kMinSilenceMs) : 0;
      for (int pe = 0; pe < cfg_.npes; ++pe) {
        std::shared_ptr<Peer> peer = PeerAt(pe);
        if (pe == cfg_.rank || !peer || !peer->alive.load()) continue;
        Send(peer, Request(Op::Ping, 0, 0), nullptr, 0);  // the reply only refreshes last_rx
        if (limit && NowMs() - peer->last_rx.load() > limit) FailPeer(peer);
      }
      lk.lock();
    }
  }

  // Runs a job on an idle worker, or on a new one if none is idle (so nested calls never wait for a free thread).
  void Dispatch(std::function<void()> job) {
    std::lock_guard<std::mutex> lk(pool_mu_);
    if (stop_.load()) return;
    if (idle_ > 0) {
      --idle_;  // reserve the idle worker for this job
      jobs_.push_back(std::move(job));
      pool_cv_.notify_one();
      return;
    }
    workers_.emplace_back([this, job = std::move(job)]() mutable {
      job();
      Worker();
    });
  }

  void Worker() {
    std::unique_lock<std::mutex> lk(pool_mu_);
    for (;;) {
      ++idle_;
      pool_cv_.wait(lk, [&] { return !jobs_.empty() || stop_.load(); });
      if (jobs_.empty()) return;
      std::function<void()> job = std::move(jobs_.front());
      jobs_.pop_front();
      lk.unlock();
      job();
      lk.lock();
    }
  }

 public:
  bool Handshake(int fd, int expected_rank) {
    if (!SendAll(fd, &Hello(), sizeof(WireHeader))) return false;
    WireHeader remote{};
    if (!RecvAll(fd, &remote, sizeof(remote))) return false;
    return CheckHello(remote) && remote.rank == static_cast<uint32_t>(expected_rank);
  }

  // Our greeting: version, rank, number of PEs, heap size, byte order and word size.
  const WireHeader& Hello() {
    hello_ = WireHeader{};
    hello_.magic = kMagic;
    hello_.version = kVersion;
    hello_.op = static_cast<uint16_t>(Op::Hello);
    hello_.rank = static_cast<uint32_t>(cfg_.rank);
    hello_.npes = static_cast<uint32_t>(cfg_.npes);
    hello_.heap_bytes = cfg_.heap_bytes;
    hello_.flags = LittleEndian() ? 1 : 0;
    hello_.width = sizeof(void*);
    return hello_;
  }

  // Everything except the rank, which the caller checks.
  bool CheckHello(const WireHeader& remote) const {
    return remote.magic == kMagic && remote.version == kVersion && remote.op == static_cast<uint16_t>(Op::Hello) &&
           remote.npes == static_cast<uint32_t>(cfg_.npes) && remote.heap_bytes == cfg_.heap_bytes &&
           remote.flags == (LittleEndian() ? 1u : 0u) && remote.width == sizeof(void*);
  }

  int HandshakeMs() const { return cfg_.timeout_ms ? cfg_.timeout_ms : kDefaultHandshakeMs; }

  bool InstallPeer(int rank, int fd) {
    SetTimeouts(fd, HandshakeMs(), HandshakeMs());
    if (!Handshake(fd, rank)) return false;
    return InstallPeerAfterHandshake(rank, fd);
  }

  // Both sides finish here: TCP_NODELAY, no receive timeout (an idle connection is normal; the heartbeat
  // notices a silent peer), and a send timeout so a frozen peer cannot block a sender for ever.
  bool InstallPeerAfterHandshake(int rank, int fd) {
    int one = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    if (!SetTimeouts(fd, 0, cfg_.timeout_ms)) return false;
    auto peer = std::make_shared<Peer>();
    peer->rank = rank;
    peer->fd.store(fd);
    peer->alive.store(true);
    peer->last_rx.store(NowMs());
    std::lock_guard<std::mutex> lk(peers_mu_);
    if (rank < 0 || rank >= static_cast<int>(peers_.size()) || peers_[rank]) return false;
    peers_[rank] = peer;
    return true;
  }

  const Config cfg_;
  OpHandler* const handler_;
  int listener_;
  WireHeader hello_{};
  std::vector<std::shared_ptr<Peer>> peers_{static_cast<size_t>(cfg_.npes)};
  std::mutex peers_mu_;
  std::atomic<uint64_t> next_id_;
  std::atomic<bool> stop_;
  std::atomic<bool> started_;
  std::thread heartbeat_;
  std::mutex hb_mu_;
  std::condition_variable hb_cv_;
  std::mutex pending_mu_;
  std::map<uint64_t, std::shared_ptr<Pending>> pending_;
  std::mutex pool_mu_;
  std::condition_variable pool_cv_;
  std::deque<std::function<void()>> jobs_;
  std::vector<std::thread> workers_;
  int idle_ = 0;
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
  if (!rank_env) { *err = PGX_ERR_ARG; return cfg; }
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
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(transport->HandshakeMs());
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
    // Wait for the higher-ranked peers, but not for ever: a missing peer is an error, not a hang.
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
    int ready = 0;
    if (left.count() > 0) {
      pollfd pfd{listener, POLLIN, 0};
      ready = ::poll(&pfd, 1, static_cast<int>(left.count()));
      if (ready < 0 && errno == EINTR) continue;
    }
    if (ready <= 0) {
      std::fprintf(stderr, "pgasnet: timed out waiting for %d more peer(s) to connect\n", cfg.npes - accepted);
      *err = PGX_ERR_UNREACHABLE;
      return nullptr;
    }
    int fd = ::accept(listener, nullptr, nullptr);
    if (fd < 0) {
      if (errno == EINTR) continue;
      std::fprintf(stderr, "pgasnet: accept failed: %s\n", std::strerror(errno));
      *err = PGX_ERR_UNREACHABLE;
      return nullptr;
    }
    SetTimeouts(fd, transport->HandshakeMs(), transport->HandshakeMs());
    WireHeader hello{};
    if (!RecvAll(fd, &hello, sizeof(hello)) || !transport->CheckHello(hello) || hello.rank <= static_cast<uint32_t>(cfg.rank) ||
        hello.rank >= static_cast<uint32_t>(cfg.npes)) {
      CloseFd(&fd);
      continue;  // a stray or mismatching connection: ignore it and keep waiting
    }
    if (!SendAll(fd, &transport->Hello(), sizeof(WireHeader)) ||
        !transport->InstallPeerAfterHandshake(static_cast<int>(hello.rank), fd)) {
      CloseFd(&fd);
      std::fprintf(stderr, "pgasnet: failed to accept/handshake peer %u\n", hello.rank);
      *err = PGX_ERR_PROTO;
      return nullptr;
    }
    ++accepted;
  }
  CloseFd(&transport->listener_);  // the transport owns it: closing our copy of the number would leave a stale one for Shutdown
  return transport;
}

}  // namespace pgx
