#pragma once
// 局域网 TCP 传输层接口。asio 只在 asio_impl.cpp 里展开，本头文件不包含任何
// asio 头。
//
// 传输层只管"消息边界"：帧格式 = [4 字节大端长度 N][N 字节 UTF-8 消息]，
// 单帧上限 4 MiB；消息内容由上层解释（本项目为 JSON 文本）。
//
// 线程模型：
//   * 每个 Server / Client 内部有一个后台 IO 线程（单线程事件循环）。
//   * on_connect / on_disconnect / on_message / on_connected / on_disconnected
//     都在 IO 线程上触发；回调里不要做阻塞操作。
//   * start / stop / connect / disconnect / send / close_connection
//   可从任意线程调用
//     （stop 与析构不可在 IO 线程回调里调用，会 join 自身）。

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace net {

class Server {
public:
  Server();
  ~Server();
  Server(const Server &) = delete;
  Server &operator=(const Server &) = delete;

  // ---- 回调：在 IO 线程触发 ----
  std::function<void(int conn_id)>
      on_connect; // 新连接接入（此时 conn_id 有效）
  std::function<void(int conn_id)>
      on_disconnect; // 连接已关闭（接下来 conn_id 失效）
  std::function<void(int conn_id, const std::string &message)> on_message;

  // 监听 0.0.0.0:port。失败返回 false 并填充 error。
  bool start(std::uint16_t port, std::string *error = nullptr);
  // 停止监听并关闭所有连接，等待 IO 线程结束。
  void stop();

  // 线程安全。conn 不存在或已关闭时消息被丢弃。
  bool send(int conn_id, const std::string &message);
  // 线程安全。主动关闭某连接（会触发 on_disconnect）。
  void close_connection(int conn_id);
  // 对端 IP 文本（IPv4，如 "192.168.1.23"）；连接不存在返回空串。
  // 建议在 on_connect / on_message 回调（IO 线程）中调用。
  std::string peer_address(int conn_id) const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class Client {
public:
  Client();
  ~Client();
  Client(const Client &) = delete;
  Client &operator=(const Client &) = delete;

  // ---- 回调：在 IO 线程触发 ----
  std::function<void()> on_connected; // TCP 连接建立
  // 连接失败 / 连接意外断开时触发（reason 为可读说明）。主动 disconnect
  // 不触发。
  std::function<void(const std::string &reason)> on_disconnected;
  std::function<void(const std::string &message)> on_message;

  // 异步连接（host 可为 IPv4 或主机名）。
  // 会静默取消尚未完成的旧连接或上一次连接，被取消的旧连接不再触发任何回调。
  // 成功触发 on_connected；失败触发 on_disconnected(reason)。
  void connect(const std::string &host, std::uint16_t port);
  // 主动断开，不触发 on_disconnected。
  void disconnect();
  bool is_connected() const;
  // 线程安全。未连接时返回 false 并丢弃消息。
  bool send(const std::string &message);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace net
