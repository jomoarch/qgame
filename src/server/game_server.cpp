#include "server/game_server.hpp"

#include <algorithm>
#include <utility>

namespace server {
namespace {

std::string trim_copy(std::string_view s) {
  std::size_t b = 0;
  std::size_t e = s.size();
  while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n'))
    ++b;
  while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' ||
                   s[e - 1] == '\n'))
    --e;
  return std::string(s.substr(b, e - b));
}

// 按 UTF-8 字符边界截断到不超过 max_bytes
std::string utf8_truncate(std::string_view s, std::size_t max_bytes) {
  if (s.size() <= max_bytes)
    return std::string(s);
  std::size_t cut = max_bytes;
  while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80)
    --cut;
  return std::string(s.substr(0, cut));
}

std::string strip_control(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (const unsigned char c : s) {
    if (c >= 0x20 && c != 0x7F)
      out += static_cast<char>(c);
  }
  return out;
}

std::string sanitize_name(std::string_view raw, int cid) {
  std::string s = utf8_truncate(strip_control(trim_copy(raw)), 24);
  if (s.empty())
    s = "玩家" + std::to_string(cid);
  return s;
}

std::string sanitize_room_name(std::string_view raw, int room_id) {
  std::string s = utf8_truncate(strip_control(trim_copy(raw)), 64);
  if (s.empty())
    s = "房间" + std::to_string(room_id);
  return s;
}

// 房间「名称」(#编号)
std::string room_tag(const std::string &name, int id) {
  return "「" + name + "」(#" + std::to_string(id) + ")";
}

// 名称 (IP)；IP 不可用时退化只显示名称
std::string member_with_ip(const std::string &name, const std::string &ip) {
  return ip.empty() ? name : name + " (" + ip + ")";
}

}  // namespace

GameServer::GameServer() : rng_(std::random_device{}()) {
  net_.on_connect = [this](int cid) { handle_connect(cid); };
  net_.on_disconnect = [this](int cid) { handle_disconnect(cid); };
  net_.on_message = [this](int cid, const std::string &text) {
    handle_message(cid, text);
  };
}

GameServer::~GameServer() { stop(); }

void GameServer::set_first_seat_override(int seat) {
  first_seat_override_ = (seat == 0 || seat == 1) ? seat : -1;
}

int GameServer::pick_first_seat() {
  if (first_seat_override_ == 0 || first_seat_override_ == 1)
    return first_seat_override_;
  return static_cast<int>(rng_() & 1u);
}

bool GameServer::start(std::uint16_t port, std::string *error) {
  if (started_) {
    if (error)
      *error = "服务已在运行";
    return false;
  }
  if (!net_.start(port, error))
    return false;
  started_ = true;
  return true;
}

void GameServer::stop() {
  if (!started_)
    return;
  started_ = false;
  net_.stop();
}

// ---------------------------------------------------------------- 回调

void GameServer::handle_connect(int cid) {
  Member m;
  m.id = cid;
  m.ip = net_.peer_address(cid);
  members_[cid] = m;
}

void GameServer::handle_disconnect(int cid) {
  const auto mit = members_.find(cid);
  if (mit == members_.end())
    return;
  const Member before = mit->second;
  const int rid = before.room;
  std::string rname;
  if (const Room *room = find_room(rid))
    rname = room->name;
  remove_from_room(cid, false);
  members_.erase(mit);
  broadcast_rooms();
  if (before.hello) {
    log_activity(member_with_ip(before.name, before.ip) +
                 " 断开了与服务器的连接");
    if (rid != 0 && !rname.empty()) {
      if (before.player)
        log_activity(before.name + " 离开了房间" + room_tag(rname, rid) +
                     "（掉线），房间已解散");
      else
        log_activity(before.name + " 退出了房间" + room_tag(rname, rid) +
                     " 的观战（掉线）");
    }
  }
}

void GameServer::handle_message(int cid, const std::string &text) {
  json::Value msg;
  std::string err;
  if (!json::Value::parse(text, msg, &err) || !msg.is_object()) {
    send_error(cid, "消息不是合法的 JSON 对象");
    return;
  }
  handle(cid, msg);
}

void GameServer::handle(int cid, const json::Value &msg) {
  const auto mit = members_.find(cid);
  if (mit == members_.end())
    return;
  Member &self = mit->second;
  const std::string &type = msg.at("type").as_string();

  if (type == "hello") {
    if (self.hello) {
      send_error(cid, "已经登录过了");
      return;
    }
    self.name = sanitize_name(msg.at("name").as_string(), cid);
    self.hello = true;
    json::Value w = json::Value::object();
    w["type"] = "welcome";
    w["id"] = cid;
    w["name"] = self.name;
    send_json(cid, w);
    send_json(cid, rooms_json());
    log_activity(member_with_ip(self.name, self.ip) + " 连接到服务器");
    return;
  }

  if (!self.hello) {
    send_error(cid, "请先发送 hello");
    return;
  }

  if (type == "rename") {
    do_rename(cid, self, msg);
  } else if (type == "list") {
    send_json(cid, rooms_json());
  } else if (type == "create") {
    do_create(cid, self, msg);
  } else if (type == "join") {
    do_join(cid, self, msg);
  } else if (type == "leave") {
    if (self.room == 0) {
      send_error(cid, "当前不在房间中");
      return;
    }
    const Member before = self;
    const int rid = self.room;
    std::string rname;
    if (const Room *room = find_room(rid))
      rname = room->name;
    remove_from_room(cid, true);
    if (!rname.empty()) {
      if (before.player)
        log_activity(before.name + " 离开了房间" + room_tag(rname, rid) +
                     "，房间已解散");
      else
        log_activity(before.name + " 退出了房间" + room_tag(rname, rid) +
                     " 的观战");
    }
    broadcast_rooms();
  } else if (type == "action") {
    do_action(cid, self, msg);
  } else if (type == "restart") {
    do_restart(cid, self);
  } else if (type == "snapshot") {
    do_snapshot(cid, self, msg);
  } else if (type == "sync_request") {
    do_sync_request(cid, self);
  } else {
    send_error(cid, "未知消息类型: " + type);
  }
}

// ---------------------------------------------------------------- 命令

void GameServer::do_rename(int cid, Member &self, const json::Value &msg) {
  // 改名不需要重连：更新成员名后，刷新他所在房间的成员列表与大厅列表
  const std::string old_name = self.name;
  self.name = sanitize_name(msg.at("name").as_string(), cid);
  if (old_name != self.name)
    log_activity(old_name + " 改名为 " + self.name);
  if (self.room != 0) {
    Room *room = find_room(self.room);
    if (room)
      send_room_state(*room);
  }
  broadcast_rooms();
}

void GameServer::do_create(int cid, Member &self, const json::Value &msg) {
  if (self.room != 0) {
    send_error(cid, "请先离开当前房间");
    return;
  }
  const int id = next_room_id_++;
  Room room;
  room.id = id;
  room.name = sanitize_room_name(msg.at("name").as_string(), id);
  room.seats[0] = cid;
  rooms_[id] = std::move(room);
  self.room = id;
  self.player = true;
  self.seat = 0;
  send_json(cid, room_json(rooms_[id], self));
  log_activity(self.name + " 创建了房间" + room_tag(rooms_[id].name, id));
  broadcast_rooms();
}

void GameServer::do_join(int cid, Member &self, const json::Value &msg) {
  if (self.room != 0) {
    send_error(cid, "请先离开当前房间");
    return;
  }
  const int rid = static_cast<int>(msg.at("room").as_int(0));
  const std::string &role = msg.at("role").as_string();
  Room *room = find_room(rid);
  if (!room) {
    send_error(cid, "房间不存在");
    return;
  }
  if (role == "player") {
    int seat = -1;
    if (room->seats[1] == 0)
      seat = 1;
    else if (room->seats[0] == 0)
      seat = 0;
    if (seat < 0) {
      send_error(cid, "房间已满");
      return;
    }
    room->seats[seat] = cid;
    self.room = rid;
    self.player = true;
    self.seat = seat;
    send_room_state(*room);
    log_activity(self.name + " 加入了房间" + room_tag(room->name, rid));
    if (playing(*room))
      broadcast_game_start(*room);
    broadcast_rooms();
  } else if (role == "observer") {
    room->observers.push_back(cid);
    self.room = rid;
    self.player = false;
    self.seat = -1;
    send_room_state(*room);
    request_snapshot(*room, cid);
    log_activity(self.name + " 开始观战房间" + room_tag(room->name, rid));
    broadcast_rooms();
  } else {
    send_error(cid, "无效的房间角色");
  }
}

void GameServer::do_action(int cid, const Member &self,
                           const json::Value &msg) {
  if (self.room == 0 || !self.player) {
    send_error(cid, "当前角色不能操作棋盘");
    return;
  }
  Room *room = find_room(self.room);
  if (!room) {
    send_error(cid, "房间不存在");
    return;
  }
  if (!playing(*room)) {
    send_error(cid, "对局尚未开始");
    return;
  }
  const json::Value &op = msg.at("op");
  if (!op.is_object()) {
    send_error(cid, "操作格式错误");
    return;
  }
  json::Value fwd = json::Value::object();
  fwd["type"] = "action";
  fwd["seat"] = self.seat;
  fwd["op"] = op;
  for (int s = 0; s < 2; ++s) {
    if (room->seats[s] != 0 && room->seats[s] != cid)
      send_json(room->seats[s], fwd);
  }
  for (const int o : room->observers) {
    if (o != cid)
      send_json(o, fwd);
  }
  // 活动消息：谁在哪个房间做了什么操作
  const std::string &t = op.at("t").as_string();
  const int ax = static_cast<int>(op.at("x").as_int(0));
  const int ay = static_cast<int>(op.at("y").as_int(0));
  const int ad = static_cast<int>(op.at("d").as_int(0));
  std::string what;
  if (t == "m")
    what = "移动棋子至 (" + std::to_string(ax + 1) + ", " +
           std::to_string(ay + 1) + ")";
  else if (t == "w")
    what = std::string("放置") + (ad == 0 ? "横墙" : "竖墙") + " (" +
           std::to_string(ax + 1) + ", " + std::to_string(ay + 1) + ")";
  else if (t == "r")
    what = "认输";
  else
    what = "执行了操作";
  log_activity(self.name + " 在房间" + room_tag(room->name, room->id) + " " +
               what);
}

void GameServer::do_restart(int cid, const Member &self) {
  if (self.room == 0 || !self.player) {
    send_error(cid, "只有玩家可以重开对局");
    return;
  }
  Room *room = find_room(self.room);
  if (!room)
    return;
  if (!playing(*room)) {
    send_error(cid, "对局尚未开始");
    return;
  }
  // 重开需要双方确认：记录本座位同意，并告知请求方"等待对方"。
  room->restart_agree[static_cast<std::size_t>(self.seat)] = true;
  json::Value wait = json::Value::object();
  wait["type"] = "restart_wait";
  send_json(cid, wait);
  log_activity(self.name + " 在房间" + room_tag(room->name, room->id) +
               " 请求重开对局");

  const int other = 1 - self.seat;
  if (room->restart_agree[static_cast<std::size_t>(other)]) {
    // 两名玩家都同意 → 新一局（先手随机，投票在 broadcast_game_start 里清空）
    broadcast_game_start(*room);
  } else {
    // 提醒对方：有人请求重开，点"重开"即同意
    json::Value req = json::Value::object();
    req["type"] = "restart_request";
    req["seat"] = self.seat;
    send_json(room->seats[static_cast<std::size_t>(other)], req);
  }
}

void GameServer::do_snapshot(int cid, const Member &self,
                             const json::Value &msg) {
  if (self.room == 0 || !self.player) {
    send_error(cid, "只有玩家可以发送快照");
    return;
  }
  Room *room = find_room(self.room);
  if (!room)
    return;
  const int to = static_cast<int>(msg.at("to").as_int(0));
  if (to == 0 || to == cid)
    return;
  const auto oit = members_.find(to);
  if (oit == members_.end() || oit->second.room != room->id) {
    send_error(cid, "快照目标不在房间内");
    return;
  }
  const json::Value &snap = msg.at("snapshot");
  if (!snap.is_object()) {
    send_error(cid, "快照格式错误");
    return;
  }
  json::Value fwd = json::Value::object();
  fwd["type"] = "snapshot";
  fwd["snapshot"] = snap;
  send_json(to, fwd);
}

void GameServer::do_sync_request(int cid, const Member &self) {
  if (self.room == 0 || self.player) {
    send_error(cid, "只有观战者可以请求同步");
    return;
  }
  Room *room = find_room(self.room);
  if (!room)
    return;
  request_snapshot(*room, cid);
}

// ---------------------------------------------------------------- 房间辅助

GameServer::Room *GameServer::find_room(int id) {
  const auto it = rooms_.find(id);
  return it == rooms_.end() ? nullptr : &it->second;
}

bool GameServer::playing(const Room &room) {
  return room.seats[0] != 0 && room.seats[1] != 0;
}

json::Value GameServer::rooms_json() const {
  json::Value list = json::Value::array();
  for (const auto &kv : rooms_) {
    const Room &r = kv.second;
    json::Value item = json::Value::object();
    item["id"] = r.id;
    item["name"] = r.name;
    json::Value ps = json::Value::array();
    for (int s = 0; s < 2; ++s) {
      if (r.seats[s] == 0)
        continue;
      const auto mit = members_.find(r.seats[s]);
      if (mit == members_.end())
        continue;
      json::Value p = json::Value::object();
      p["seat"] = s;
      p["name"] = mit->second.name;
      ps.push(std::move(p));
    }
    item["players"] = std::move(ps);
    item["observers"] = static_cast<int>(r.observers.size());
    item["playing"] = playing(r);
    list.push(std::move(item));
  }
  json::Value out = json::Value::object();
  out["type"] = "rooms";
  out["rooms"] = std::move(list);
  return out;
}

json::Value GameServer::room_json(const Room &room, const Member &self) const {
  json::Value v = json::Value::object();
  v["type"] = "room";
  v["id"] = room.id;
  v["name"] = room.name;
  v["role"] = self.player ? "player" : "observer";
  v["seat"] = self.player ? self.seat : -1;
  v["playing"] = playing(room);

  json::Value ps = json::Value::array();
  for (int s = 0; s < 2; ++s) {
    if (room.seats[s] == 0)
      continue;
    const auto mit = members_.find(room.seats[s]);
    if (mit == members_.end())
      continue;
    json::Value p = json::Value::object();
    p["seat"] = s;
    p["name"] = mit->second.name;
    ps.push(std::move(p));
  }
  v["players"] = std::move(ps);

  json::Value obs = json::Value::array();
  for (const int oid : room.observers) {
    const auto mit = members_.find(oid);
    if (mit == members_.end())
      continue;
    json::Value o = json::Value::object();
    o["id"] = oid;
    o["name"] = mit->second.name;
    obs.push(std::move(o));
  }
  v["observers"] = std::move(obs);
  return v;
}

void GameServer::send_room_state(const Room &room) {
  for (int s = 0; s < 2; ++s) {
    const int cid = room.seats[s];
    if (cid == 0)
      continue;
    const auto mit = members_.find(cid);
    if (mit != members_.end())
      send_json(cid, room_json(room, mit->second));
  }
  for (const int cid : room.observers) {
    const auto mit = members_.find(cid);
    if (mit != members_.end())
      send_json(cid, room_json(room, mit->second));
  }
}

void GameServer::broadcast_rooms() {
  const json::Value list = rooms_json();
  for (const auto &kv : members_) {
    const Member &m = kv.second;
    if (m.hello && m.room == 0)
      send_json(m.id, list);
  }
}

void GameServer::broadcast_game_start(Room &room) {
  // 新一局：清空上一局的重开确认，随机决定先手座位
  room.restart_agree = {{false, false}};
  const int first = pick_first_seat();
  json::Value v = json::Value::object();
  v["type"] = "game_start";
  v["first"] = first;
  for (int s = 0; s < 2; ++s) {
    if (room.seats[s] != 0)
      send_json(room.seats[s], v);
  }
  for (const int oid : room.observers)
    send_json(oid, v);
  std::string first_name = "座位 " + std::to_string(first + 1);
  const int first_cid = (first == 0 || first == 1) ? room.seats[first] : 0;
  if (first_cid != 0) {
    const auto mit = members_.find(first_cid);
    if (mit != members_.end())
      first_name = mit->second.name;
  }
  log_activity("房间" + room_tag(room.name, room.id) + " 对局开始，先手：" +
               first_name);
}

void GameServer::request_snapshot(const Room &room, int observer_cid) {
  const int target = room.seats[0] != 0 ? room.seats[0] : room.seats[1];
  if (target == 0)
    return;
  json::Value v = json::Value::object();
  v["type"] = "snapshot_request";
  v["to"] = observer_cid;
  send_json(target, v);
}

void GameServer::remove_from_room(int cid, bool notify_self) {
  const auto mit = members_.find(cid);
  if (mit == members_.end())
    return;
  Member &self = mit->second;
  if (self.room == 0)
    return;

  const int rid = self.room;
  self.room = 0;
  const auto rit = rooms_.find(rid);

  if (self.player) {
    self.player = false;
    self.seat = -1;
    if (rit == rooms_.end()) {
      if (notify_self) {
        json::Value l = json::Value::object();
        l["type"] = "left";
        send_json(cid, l);
      }
      return;
    }
    // 玩家离开 → 解散房间，踢出其他成员（对手 / 观战者）
    Room room = rit->second;
    rooms_.erase(rit);
    std::vector<int> others;
    for (int s = 0; s < 2; ++s) {
      if (room.seats[s] != 0 && room.seats[s] != cid)
        others.push_back(room.seats[s]);
    }
    for (const int oid : room.observers) {
      if (oid != cid)
        others.push_back(oid);
    }
    json::Value closed = json::Value::object();
    closed["type"] = "room_closed";
    closed["reason"] = "玩家离开了房间";
    for (const int oid : others) {
      const auto oit = members_.find(oid);
      if (oit == members_.end())
        continue;
      oit->second.room = 0;
      oit->second.player = false;
      oit->second.seat = -1;
      send_json(oid, closed);
    }
    if (notify_self) {
      json::Value l = json::Value::object();
      l["type"] = "left";
      send_json(cid, l);
    }
  } else {
    if (rit != rooms_.end()) {
      Room &room = rit->second;
      room.observers.erase(
          std::remove(room.observers.begin(), room.observers.end(), cid),
          room.observers.end());
      if (notify_self) {
        json::Value l = json::Value::object();
        l["type"] = "left";
        send_json(cid, l);
      }
      send_room_state(room);
    } else if (notify_self) {
      json::Value l = json::Value::object();
      l["type"] = "left";
      send_json(cid, l);
    }
  }
}

// ---------------------------------------------------------------- 发送

void GameServer::send_json(int cid, const json::Value &v) {
  net_.send(cid, v.dump());
}

void GameServer::send_error(int cid, const std::string &message) {
  json::Value v = json::Value::object();
  v["type"] = "error";
  v["message"] = message;
  send_json(cid, v);
}

void GameServer::log_activity(const std::string &text) {
  if (on_activity)
    on_activity(text);
}

} // namespace server
