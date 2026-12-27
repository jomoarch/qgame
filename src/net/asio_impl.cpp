// 全项目唯一展开 <asio.hpp> 的翻译单元：Server / Client 的 PIMPL 实现都在这里。
// 其他 .cpp 只包含 net/net.hpp，不直接接触 asio 模板，编译快很多。
#include "net/net.hpp"

#include <asio.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace net {
namespace {

constexpr std::uint32_t kMaxFrame = 4u * 1024u * 1024u; // 单帧上限 4 MiB

// asio 在 Windows 上的 error_code::message() 是系统 ANSI(GBK) 文本，转成 UTF-8
// 再给上层显示
std::string sys_msg(const asio::error_code &ec) {
#ifdef _WIN32
  const std::string raw = ec.message();
  if (raw.empty())
    return raw;
  const int n = MultiByteToWideChar(CP_ACP, 0, raw.data(),
                                    static_cast<int>(raw.size()), nullptr, 0);
  if (n <= 0)
    return raw;
  std::wstring w(static_cast<std::size_t>(n), L'\0');
  MultiByteToWideChar(CP_ACP, 0, raw.data(), static_cast<int>(raw.size()),
                      &w[0], n);
  const int m = WideCharToMultiByte(CP_UTF8, 0, w.data(), n, nullptr, 0,
                                    nullptr, nullptr);
  if (m <= 0)
    return raw;
  std::string out(static_cast<std::size_t>(m), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), n, &out[0], m, nullptr, nullptr);
  return out;
#else
  return ec.message();
#endif
}

std::string encode_frame(const std::string &msg) {
  const std::uint32_t n = static_cast<std::uint32_t>(msg.size());
  std::string frame;
  frame.resize(4 + msg.size());
  frame[0] = static_cast<char>((n >> 24) & 0xFF);
  frame[1] = static_cast<char>((n >> 16) & 0xFF);
  frame[2] = static_cast<char>((n >> 8) & 0xFF);
  frame[3] = static_cast<char>(n & 0xFF);
  if (!msg.empty())
    std::memcpy(&frame[4], msg.data(), msg.size());
  return frame;
}

std::uint32_t decode_len(const char *p) {
  const auto *u = reinterpret_cast<const unsigned char *>(p);
  return (static_cast<std::uint32_t>(u[0]) << 24) |
         (static_cast<std::uint32_t>(u[1]) << 16) |
         (static_cast<std::uint32_t>(u[2]) << 8) |
         static_cast<std::uint32_t>(u[3]);
}

} // namespace

// ================================================================ Server

struct Server::Impl {
  struct Conn {
    asio::ip::tcp::socket sock;
    int id = 0;
    std::string peer_ip;
    std::array<char, 4> head{};
    std::string body;
    std::deque<std::string> write_q;
    bool closed = false;

    Conn(asio::ip::tcp::socket s, int i) : sock(std::move(s)), id(i) {}
  };

  using Work = asio::executor_work_guard<asio::io_context::executor_type>;

  Server &owner;
  asio::io_context io;
  asio::ip::tcp::acceptor acceptor;
  std::unique_ptr<Work> work;
  std::thread thread;
  std::thread::id io_tid;
  std::atomic<bool> running{false};
  int next_id = 1;
  std::map<int, std::shared_ptr<Conn>> conns;

  explicit Impl(Server &o) : owner(o), acceptor(io) {}

  bool on_io_thread() const { return std::this_thread::get_id() == io_tid; }

  void do_accept() {
    if (!running.load())
      return;
    acceptor.async_accept(
        [this](const asio::error_code &ec, asio::ip::tcp::socket s) {
          if (ec)
            return; // 被关闭（operation_aborted）或其他 accept 错误：停止
                    // accept 循环
          std::string peer_ip;
          {
            asio::error_code ep_ec;
            const auto ep = s.remote_endpoint(ep_ec);
            if (!ep_ec)
              peer_ip = ep.address().to_string();
          }
          auto c = std::make_shared<Conn>(std::move(s), next_id++);
          c->peer_ip = std::move(peer_ip);
          asio::error_code ignored;
          c->sock.set_option(asio::ip::tcp::no_delay(true), ignored);
          conns[c->id] = c;
          if (owner.on_connect)
            owner.on_connect(c->id);
          if (!c->closed)
            start_read(c);
          do_accept();
        });
  }

  void start_read(const std::shared_ptr<Conn> &c) {
    asio::async_read(c->sock, asio::buffer(c->head),
                     [this, c](const asio::error_code &ec, std::size_t) {
                       if (ec) {
                         drop(c);
                         return;
                       }
                       const std::uint32_t len = decode_len(c->head.data());
                       if (len > kMaxFrame) {
                         drop(c);
                         return;
                       }
                       if (len == 0) {
                         finish_message(c, std::string());
                         return;
                       }
                       c->body.assign(len, '\0');
                       asio::async_read(
                           c->sock, asio::buffer(c->body.data(), len),
                           [this, c](const asio::error_code &ec2, std::size_t) {
                             if (ec2) {
                               drop(c);
                               return;
                             }
                             finish_message(c, c->body);
                           });
                     });
  }

  void finish_message(const std::shared_ptr<Conn> &c, const std::string &msg) {
    if (owner.on_message)
      owner.on_message(c->id, msg);
    if (!c->closed)
      start_read(c);
  }

  void start_write(const std::shared_ptr<Conn> &c) {
    asio::async_write(c->sock, asio::buffer(c->write_q.front()),
                      [this, c](const asio::error_code &ec, std::size_t) {
                        if (ec) {
                          drop(c);
                          return;
                        }
                        c->write_q.pop_front();
                        if (!c->write_q.empty())
                          start_write(c);
                      });
  }

  void enqueue(int id, const std::string &msg) {
    const auto it = conns.find(id);
    if (it == conns.end())
      return;
    const std::shared_ptr<Conn> &c = it->second;
    if (c->closed)
      return;
    std::string frame = encode_frame(msg);
    const bool idle = c->write_q.empty();
    c->write_q.push_back(std::move(frame));
    if (idle)
      start_write(c);
  }

  void drop(const std::shared_ptr<Conn> &c) {
    if (c->closed)
      return;
    c->closed = true;
    asio::error_code ignored;
    c->sock.shutdown(asio::ip::tcp::socket::shutdown_both, ignored);
    c->sock.close(ignored);
    conns.erase(c->id);
    if (owner.on_disconnect)
      owner.on_disconnect(c->id);
  }
};

Server::Server() : impl_(std::make_unique<Impl>(*this)) {}

Server::~Server() { stop(); }

bool Server::start(std::uint16_t port, std::string *error) {
  Impl &im = *impl_;
  if (im.running.load()) {
    if (error)
      *error = "服务已在运行";
    return false;
  }
  asio::error_code ec;
  im.acceptor.open(asio::ip::tcp::v4(), ec);
  if (!ec)
    im.acceptor.set_option(asio::ip::tcp::acceptor::reuse_address(true), ec);
  if (!ec)
    im.acceptor.bind(asio::ip::tcp::endpoint(asio::ip::tcp::v4(), port), ec);
  if (!ec)
    im.acceptor.listen(asio::socket_base::max_listen_connections, ec);
  if (ec) {
    if (error)
      *error = ec.message();
    asio::error_code ignored;
    im.acceptor.close(ignored);
    return false;
  }
  im.work = std::make_unique<Impl::Work>(asio::make_work_guard(im.io));
  im.running.store(true);
  im.thread = std::thread([&im] {
    im.io_tid = std::this_thread::get_id();
    im.io.run();
  });
  asio::post(im.io, [&im] { im.do_accept(); });
  return true;
}

void Server::stop() {
  Impl &im = *impl_;
  if (!im.running.exchange(false))
    return;
  asio::post(im.io, [&im] {
    asio::error_code ignored;
    im.acceptor.close(ignored);
    std::vector<std::shared_ptr<Impl::Conn>> all;
    all.reserve(im.conns.size());
    for (const auto &kv : im.conns)
      all.push_back(kv.second);
    for (const auto &c : all)
      im.drop(c);
    im.work.reset();
  });
  if (im.thread.joinable())
    im.thread.join();
}

bool Server::send(int conn_id, const std::string &message) {
  Impl &im = *impl_;
  if (!im.running.load())
    return false;
  if (im.on_io_thread()) {
    im.enqueue(conn_id, message);
  } else {
    asio::post(im.io,
               [&im, conn_id, message] { im.enqueue(conn_id, message); });
  }
  return true;
}

void Server::close_connection(int conn_id) {
  Impl &im = *impl_;
  if (im.on_io_thread()) {
    const auto it = im.conns.find(conn_id);
    if (it != im.conns.end())
      im.drop(it->second);
  } else {
    asio::post(im.io, [&im, conn_id] {
      const auto it = im.conns.find(conn_id);
      if (it != im.conns.end())
        im.drop(it->second);
    });
  }
}

std::string Server::peer_address(int conn_id) const {
  const Impl &im = *impl_;
  const auto it = im.conns.find(conn_id);
  return it == im.conns.end() ? std::string() : it->second->peer_ip;
}

// ================================================================ Client

struct Client::Impl {
  struct Session {
    asio::ip::tcp::socket sock;
    asio::ip::tcp::resolver resolver;
    std::uint64_t gen = 0;
    bool connected = false;
    bool closed = false;
    std::array<char, 4> head{};
    std::string body;
    std::deque<std::string> write_q;

    explicit Session(asio::io_context &io) : sock(io), resolver(io) {}
  };

  using Work = asio::executor_work_guard<asio::io_context::executor_type>;

  Client &owner;
  asio::io_context io;
  std::unique_ptr<Work> work;
  std::thread thread;
  std::thread::id io_tid;
  std::shared_ptr<Session> session;
  std::uint64_t gen_counter = 0;
  std::atomic<bool> connected{false};

  explicit Impl(Client &o) : owner(o) {
    work = std::make_unique<Work>(asio::make_work_guard(io));
    thread = std::thread([this] {
      io_tid = std::this_thread::get_id();
      io.run();
    });
  }

  bool on_io_thread() const { return std::this_thread::get_id() == io_tid; }

  void start_connect(const std::string &host, std::uint16_t port) {
    ++gen_counter;
    const std::uint64_t gen = gen_counter;
    if (session) {
      session->closed = true;
      asio::error_code ignored;
      session->sock.close(ignored);
      session.reset();
    }
    connected.store(false);

    auto s = std::make_shared<Session>(io);
    s->gen = gen;
    session = s;
    const std::string service = std::to_string(port);
    s->resolver.async_resolve(
        host, service,
        [this, s](const asio::error_code &ec,
                  const asio::ip::tcp::resolver::results_type &results) {
          if (s->closed || s->gen != gen_counter)
            return;
          if (ec || results.empty()) {
            fail_connect(s,
                         ec ? sys_msg(ec) : std::string("无法解析服务器地址"));
            return;
          }
          asio::async_connect(s->sock, results,
                              [this, s](const asio::error_code &ec2,
                                        const asio::ip::tcp::endpoint &) {
                                if (s->closed || s->gen != gen_counter)
                                  return;
                                if (ec2) {
                                  fail_connect(s, sys_msg(ec2));
                                  return;
                                }
                                asio::error_code ignored;
                                s->sock.set_option(
                                    asio::ip::tcp::no_delay(true), ignored);
                                s->connected = true;
                                connected.store(true);
                                if (owner.on_connected)
                                  owner.on_connected();
                                if (!s->closed)
                                  start_read(s);
                              });
        });
  }

  void start_read(const std::shared_ptr<Session> &s) {
    asio::async_read(s->sock, asio::buffer(s->head),
                     [this, s](const asio::error_code &ec, std::size_t) {
                       if (ec) {
                         drop(s, sys_msg(ec));
                         return;
                       }
                       const std::uint32_t len = decode_len(s->head.data());
                       if (len > kMaxFrame) {
                         drop(s, "收到的消息超过大小上限");
                         return;
                       }
                       if (len == 0) {
                         finish_message(s, std::string());
                         return;
                       }
                       s->body.assign(len, '\0');
                       asio::async_read(
                           s->sock, asio::buffer(s->body.data(), len),
                           [this, s](const asio::error_code &ec2, std::size_t) {
                             if (ec2) {
                               drop(s, sys_msg(ec2));
                               return;
                             }
                             finish_message(s, s->body);
                           });
                     });
  }

  void finish_message(const std::shared_ptr<Session> &s,
                      const std::string &msg) {
    if (s->closed || s->gen != gen_counter)
      return;
    if (owner.on_message)
      owner.on_message(msg);
    if (!s->closed && s->gen == gen_counter)
      start_read(s);
  }

  void start_write(const std::shared_ptr<Session> &s) {
    asio::async_write(s->sock, asio::buffer(s->write_q.front()),
                      [this, s](const asio::error_code &ec, std::size_t) {
                        if (ec) {
                          drop(s, ec.message());
                          return;
                        }
                        s->write_q.pop_front();
                        if (!s->write_q.empty())
                          start_write(s);
                      });
  }

  void enqueue(const std::string &msg) {
    if (!session || session->closed || !session->connected)
      return;
    auto s = session;
    std::string frame = encode_frame(msg);
    const bool idle = s->write_q.empty();
    s->write_q.push_back(std::move(frame));
    if (idle)
      start_write(s);
  }

  void fail_connect(const std::shared_ptr<Session> &s,
                    const std::string &reason) {
    if (s->closed)
      return;
    s->closed = true;
    asio::error_code ignored;
    s->sock.close(ignored);
    if (session == s)
      session.reset();
    connected.store(false);
    if (s->gen != gen_counter)
      return; // 已被新的 connect 取代：静默
    if (owner.on_disconnected)
      owner.on_disconnected(reason);
  }

  void drop(const std::shared_ptr<Session> &s, const std::string &reason) {
    if (s->closed)
      return;
    s->closed = true;
    asio::error_code ignored;
    s->sock.close(ignored);
    if (session == s)
      session.reset();
    connected.store(false);
    if (s->gen != gen_counter)
      return;
    if (owner.on_disconnected)
      owner.on_disconnected(reason);
  }

  void close_current() {
    ++gen_counter;
    if (session) {
      session->closed = true;
      asio::error_code ignored;
      session->sock.close(ignored);
      session.reset();
    }
    connected.store(false);
  }

  // 只能从外部线程调用（析构路径）。
  void shutdown() {
    asio::post(io, [this] {
      close_current();
      work.reset();
    });
    if (thread.joinable())
      thread.join();
  }
};

Client::Client() : impl_(std::make_unique<Impl>(*this)) {}

Client::~Client() { impl_->shutdown(); }

void Client::connect(const std::string &host, std::uint16_t port) {
  Impl &im = *impl_;
  if (im.on_io_thread()) {
    im.start_connect(host, port);
  } else {
    asio::post(im.io, [&im, host, port] { im.start_connect(host, port); });
  }
}

void Client::disconnect() {
  Impl &im = *impl_;
  if (im.on_io_thread()) {
    im.close_current();
  } else {
    asio::post(im.io, [&im] { im.close_current(); });
  }
}

bool Client::is_connected() const { return impl_->connected.load(); }

bool Client::send(const std::string &message) {
  Impl &im = *impl_;
  if (!im.connected.load())
    return false;
  if (im.on_io_thread()) {
    im.enqueue(message);
  } else {
    asio::post(im.io, [&im, message] { im.enqueue(message); });
  }
  return true;
}

} // namespace net
