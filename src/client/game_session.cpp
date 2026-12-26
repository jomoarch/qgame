#include "client/game_session.hpp"

#include <mutex>

#include "common/json.hpp"
#include "game/quoridor.hpp"
#include "net/net.hpp"

namespace client {

struct GameSession::Impl {
  GameSession *owner;
  mutable std::mutex m;

  // 连接与会话状态（受 m 保护）
  std::string host;
  unsigned short port = 0;
  std::string name;
  bool connected = false;
  int self_id = 0;
  Role role = Role::None;
  int seat = -1;
  int room = 0;
  bool started = false;
  quoridor::Game game;

  // 放在最后声明：析构时最先销毁，join IO 线程后其余成员才析构
  net::Client client;

  explicit Impl(GameSession *o) : owner(o) {
    client.on_connected = [this] { on_net_connected(); };
    client.on_disconnected = [this](const std::string &r) {
      on_net_disconnected(r);
    };
    client.on_message = [this](const std::string &t) { on_net_message(t); };
  }

  // ---------------- net 回调（IO 线程） ----------------

  void on_net_connected() {
    std::string n;
    {
      std::lock_guard<std::mutex> lk(m);
      n = name;
    }
    json::Value v = json::Value::object();
    v["type"] = "hello";
    v["name"] = n;
    client.send(v.dump());
  }

  void on_net_disconnected(const std::string &reason) {
    {
      std::lock_guard<std::mutex> lk(m);
      connected = false;
      self_id = 0;
      role = Role::None;
      seat = -1;
      room = 0;
      started = false;
      game.reset();
    }
    if (owner->on_disconnected)
      owner->on_disconnected(reason);
  }

  void on_net_message(const std::string &text) {
    json::Value msg;
    std::string err;
    const bool ok = json::Value::parse(text, msg, &err) && msg.is_object();
    if (!ok) {
      if (owner->on_error)
        owner->on_error("收到无法解析的消息");
      return;
    }
    handle(msg);
  }

  void handle(const json::Value &msg) {
    const std::string &type = msg.at("type").as_string();

    if (type == "welcome") {
      {
        std::lock_guard<std::mutex> lk(m);
        connected = true;
        self_id = static_cast<int>(msg.at("id").as_int(0));
        name = msg.at("name").as_string();
      }
      if (owner->on_connected)
        owner->on_connected();
      return;
    }

    if (type == "rooms") {
      const std::string out = msg.dump();
      if (owner->on_rooms)
        owner->on_rooms(out);
      return;
    }

    if (type == "room") {
      {
        std::lock_guard<std::mutex> lk(m);
        const int new_room = static_cast<int>(msg.at("id").as_int(0));
        const Role new_role = msg.at("role").as_string() == "player"
                                  ? Role::Player
                                  : Role::Observer;
        // 进入新房间或角色变化才重置对局，房间成员变更（同伴加入/观战加入）不重置
        if (new_room != room || new_role != role) {
          game.reset();
          started = false;
        }
        room = new_room;
        role = new_role;
        seat = role == Role::Player
                   ? static_cast<int>(msg.at("seat").as_int(-1))
                   : -1;
      }
      const std::string out = msg.dump();
      if (owner->on_room)
        owner->on_room(out);
      return;
    }

    if (type == "left" || type == "room_closed") {
      {
        std::lock_guard<std::mutex> lk(m);
        role = Role::None;
        seat = -1;
        room = 0;
        started = false;
        game.reset();
      }
      if (owner->on_room)
        owner->on_room(std::string());
      return;
    }

    if (type == "game_start") {
      {
        std::lock_guard<std::mutex> lk(m);
        game.reset();
        // 服务器随机决定先手：first 为 0 或 1（缺省按座位 0）
        game.set_turn(static_cast<int>(msg.at("first").as_int(0)));
        started = true;
      }
      if (owner->on_game_start)
        owner->on_game_start();
      return;
    }

    if (type == "restart_wait") {
      if (owner->on_restart_wait)
        owner->on_restart_wait();
      return;
    }

    if (type == "restart_request") {
      if (owner->on_restart_request)
        owner->on_restart_request(static_cast<int>(msg.at("seat").as_int(-1)));
      return;
    }

    if (type == "snapshot") {
      const json::Value &snap = msg.at("snapshot");
      std::string why;
      bool ok = false;
      {
        std::lock_guard<std::mutex> lk(m);
        if (snap.is_object() && game.load_snapshot(snap, &why)) {
          started = true;
          ok = true;
        } else if (why.empty()) {
          why = "快照格式无效";
        }
      }
      if (ok) {
        if (owner->on_snapshot)
          owner->on_snapshot(snap.dump());
      } else if (owner->on_error) {
        owner->on_error("观战快照无效: " + why);
      }
      return;
    }

    if (type == "action") {
      const int s = static_cast<int>(msg.at("seat").as_int(-1));
      const json::Value &op = msg.at("op");
      bool ok = false;
      bool observer = false;
      std::string why;
      std::string applied;
      {
        std::lock_guard<std::mutex> lk(m);
        observer = role == Role::Observer;
        quoridor::Action a;
        ok = (s == 0 || s == 1) && op.is_object() &&
             quoridor::Action::from_json(op, a);
        if (ok)
          ok = game.apply(s, a, &why);
        else
          why = "操作格式无效";
        if (ok)
          applied = op.dump();
      }
      if (ok) {
        if (owner->on_action)
          owner->on_action(s, applied);
      } else {
        // 观战者本地棋盘落后/不一致：向服务器重新要一份快照
        if (observer) {
          json::Value sr = json::Value::object();
          sr["type"] = "sync_request";
          client.send(sr.dump());
        }
        if (owner->on_error)
          owner->on_error("对局操作同步失败: " + why);
      }
      return;
    }

    if (type == "snapshot_request") {
      // 服务器向玩家索要当前棋盘快照（转发给刚加入的观战者）
      json::Value out = json::Value::object();
      out["type"] = "snapshot";
      {
        std::lock_guard<std::mutex> lk(m);
        if (role != Role::Player)
          return; // 只有玩家回应
        out["to"] = static_cast<long long>(msg.at("to").as_int(0));
        out["snapshot"] = game.snapshot();
      }
      client.send(out.dump());
      return;
    }

    if (type == "error") {
      if (owner->on_error)
        owner->on_error(msg.at("message").as_string());
      return;
    }
    // 未知类型：忽略，保持向前兼容
  }

  // ---------------- 本地操作 ----------------

  bool do_local(const quoridor::Action &a, std::string *why) {
    std::string action_json;
    int s = -1;
    {
      std::lock_guard<std::mutex> lk(m);
      if (!connected || role != Role::Player || !started || seat < 0) {
        if (why)
          *why = "当前角色或状态不能操作棋盘";
        return false;
      }
      std::string reason;
      if (!game.is_legal(seat, a, &reason)) {
        if (why)
          *why = reason;
        return false;
      }
      if (!game.apply(seat, a, &reason)) {
        if (why)
          *why = reason;
        return false;
      }
      s = seat;
      action_json = a.to_json().dump();
    }
    json::Value out = json::Value::object();
    out["type"] = "action";
    out["op"] = a.to_json();
    client.send(out.dump());
    if (owner->on_action)
      owner->on_action(s, action_json);
    return true;
  }
};

// ---------------------------------------------------------------- 公共接口

GameSession::GameSession() : impl_(std::make_unique<Impl>(this)) {}

GameSession::~GameSession() =
    default; // 先销毁 Impl（其中 client 先 join 线程）

void GameSession::connect(const std::string &host, unsigned short port,
                          const std::string &name) {
  Impl &im = *impl_;
  {
    std::lock_guard<std::mutex> lk(im.m);
    im.host = host;
    im.port = port;
    im.name = name;
    im.connected = false;
    im.self_id = 0;
    im.role = Role::None;
    im.seat = -1;
    im.room = 0;
    im.started = false;
    im.game.reset();
  }
  im.client.connect(host, port);
}

void GameSession::reconnect() {
  std::string host;
  std::string name;
  unsigned short port = 0;
  {
    std::lock_guard<std::mutex> lk(impl_->m);
    host = impl_->host;
    port = impl_->port;
    name = impl_->name;
  }
  if (host.empty() || port == 0)
    return;
  connect(host, port, name);
}

void GameSession::rename(const std::string &name) {
  Impl &im = *impl_;
  {
    std::lock_guard<std::mutex> lk(im.m);
    im.name = name;
    if (!im.connected)
      return;
  }
  json::Value v = json::Value::object();
  v["type"] = "rename";
  v["name"] = name;
  im.client.send(v.dump());
}

void GameSession::disconnect() {
  Impl &im = *impl_;
  im.client.disconnect();
  std::lock_guard<std::mutex> lk(im.m);
  im.connected = false;
  im.self_id = 0;
  im.role = Role::None;
  im.seat = -1;
  im.room = 0;
  im.started = false;
  im.game.reset();
}

bool GameSession::is_connected() const {
  std::lock_guard<std::mutex> lk(impl_->m);
  return impl_->connected;
}

void GameSession::request_rooms() {
  Impl &im = *impl_;
  {
    std::lock_guard<std::mutex> lk(im.m);
    if (!im.connected)
      return;
  }
  json::Value v = json::Value::object();
  v["type"] = "list";
  im.client.send(v.dump());
}

void GameSession::create_room(const std::string &room_name) {
  Impl &im = *impl_;
  {
    std::lock_guard<std::mutex> lk(im.m);
    if (!im.connected || im.room != 0)
      return;
  }
  json::Value v = json::Value::object();
  v["type"] = "create";
  v["name"] = room_name;
  im.client.send(v.dump());
}

void GameSession::join_room(int room_id, bool as_observer) {
  Impl &im = *impl_;
  {
    std::lock_guard<std::mutex> lk(im.m);
    if (!im.connected || im.room != 0 || room_id <= 0)
      return;
  }
  json::Value v = json::Value::object();
  v["type"] = "join";
  v["room"] = room_id;
  v["role"] = as_observer ? "observer" : "player";
  im.client.send(v.dump());
}

void GameSession::leave_room() {
  Impl &im = *impl_;
  {
    std::lock_guard<std::mutex> lk(im.m);
    if (!im.connected || im.room == 0)
      return;
  }
  json::Value v = json::Value::object();
  v["type"] = "leave";
  im.client.send(v.dump());
}

bool GameSession::move(int x, int y) {
  return impl_->do_local(quoridor::Action::move(x, y), nullptr);
}

bool GameSession::place_wall(int x, int y, int dir) {
  return impl_->do_local(quoridor::Action::wall(x, y, dir), nullptr);
}

bool GameSession::resign() {
  return impl_->do_local(quoridor::Action::resign(), nullptr);
}

bool GameSession::restart() {
  Impl &im = *impl_;
  {
    std::lock_guard<std::mutex> lk(im.m);
    if (!im.connected || im.role != Role::Player || im.room == 0)
      return false;
  }
  json::Value v = json::Value::object();
  v["type"] = "restart";
  im.client.send(v.dump());
  return true;
}

Role GameSession::role() const {
  std::lock_guard<std::mutex> lk(impl_->m);
  return impl_->role;
}

int GameSession::seat() const {
  std::lock_guard<std::mutex> lk(impl_->m);
  return impl_->seat;
}

int GameSession::room_id() const {
  std::lock_guard<std::mutex> lk(impl_->m);
  return impl_->room;
}

bool GameSession::game_started() const {
  std::lock_guard<std::mutex> lk(impl_->m);
  return impl_->started;
}

std::string GameSession::snapshot_json() const {
  std::lock_guard<std::mutex> lk(impl_->m);
  return impl_->game.snapshot().dump();
}

} // namespace client
