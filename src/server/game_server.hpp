#pragma once
// 局域网墙棋服务器：管理连接、大厅、房间与观战成员，转发对局操作与观战快照。
//
// 设计取舍（按需求）：
//   * 服务端不维护棋局状态：对局双方各自维护棋盘，服务器只转发操作；
//   * 服务器只校验"角色"与房间状态（观战者不能操作、对局未开始不能操作），
//     走法是否合法由各客户端的墙棋内核判断；
//   * 观战者加入房间时，服务器向房间内一名玩家请求棋盘快照，转发给观战者；
//     之后的操作广播给所有房间成员（含观战者），观战者本地内核重放操作。
//
// 消息协议（文本 JSON，一条消息一帧）：
//   C->S: hello{name} / rename{name} / list / create{name?} /
//   join{room,role:"player"|"observer"} /
//         leave / action{op} / restart / snapshot{to,snapshot} / sync_request
//   S->C: welcome{id,name} / rooms{rooms:[...]} /
//   room{id,name,role,seat,playing,players,observers} /
//         left / room_closed{reason} / game_start{first} / action{seat,op} /
//         restart_wait / restart_request{seat} /
//         snapshot_request{to} / snapshot{snapshot} / error{message}
//   * game_start.first
//   为本局先手座位（0/1，每局随机）；所有成员各自重置棋盘并由此设先手。
//   * 活动事件（连接 / 断开，建房 / 加入 / 观战 / 退出，对局操作、重开等）不再
//     通过网络下发；服务端通过 on_activity 回调按发生顺序交给宿主（控制台打印）。
//   * 认输是单方操作：作为 action{t:"r"} 立即生效并广播。
//   * 重开需要双方确认：一方 restart → 回 restart_wait 并给对方发
//   restart_request；
//     两名玩家都发过 restart 后才广播新一局 game_start{first}（投票随之清空）。
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "common/json.hpp"
#include "net/net.hpp"

namespace server {

class GameServer {
public:
  GameServer();
  ~GameServer();
  GameServer(const GameServer &) = delete;
  GameServer &operator=(const GameServer &) = delete;

  // 监听 0.0.0.0:port。失败返回 false 并填充 error。
  bool start(std::uint16_t port, std::string *error = nullptr);
  void stop();

  // 测试 / 调试用：固定每局先手座位（0 或 1）；传 -1 恢复随机。
  void set_first_seat_override(int seat);

  // 活动事件回调：在 IO 线程上按事件发生顺序同步调用（不落盘、不发网络）。
  // 宿主（qgame_server.exe）负责加时间戳后打印到控制台。
  std::function<void(const std::string &text)> on_activity;

private:
  struct Member {
    int id = 0;
    std::string name;
    std::string ip; // 对端 IP（来自传输层），用于活动消息"名称 + IP"
    bool hello = false;
    int room = 0; // 所在房间 id；0 = 大厅
    bool player = false;
    int seat = -1; // 0/1；观战者 -1
  };

  struct Room {
    int id = 0;
    std::string name;
    std::array<int, 2> seats{{0, 0}}; // 玩家连接 id；0 = 空位
    std::vector<int> observers;
    std::array<bool, 2> restart_agree{{false, false}}; // 双方重开确认
  };

  // net 回调（在 net IO 线程执行；start 之后成员只在 IO 线程访问）
  void handle_connect(int cid);
  void handle_disconnect(int cid);
  void handle_message(int cid, const std::string &text);
  void handle(int cid, const json::Value &msg);

  void send_json(int cid, const json::Value &v);
  void send_error(int cid, const std::string &message);
  // 活动事件（仅内存/控制台，不写 .log）：交给 on_activity 回调
  void log_activity(const std::string &text);

  Room *find_room(int id);
  static bool playing(const Room &room);

  json::Value rooms_json() const;
  json::Value room_json(const Room &room, const Member &self) const;
  void send_room_state(const Room &room);
  void broadcast_rooms();
  void broadcast_game_start(Room &room);
  // 本局先手座位：默认随机 0/1；set_first_seat_override 固定时返回固定值。
  int pick_first_seat();
  void request_snapshot(const Room &room, int observer_cid);

  // 把 cid 移出所在房间（玩家离开会解散房间并通知其他人）；notify_self 时给 cid
  // 回 left。
  void remove_from_room(int cid, bool notify_self);

  // 各命令处理
  void do_rename(int cid, Member &self, const json::Value &msg);
  void do_create(int cid, Member &self, const json::Value &msg);
  void do_join(int cid, Member &self, const json::Value &msg);
  void do_action(int cid, const Member &self, const json::Value &msg);
  void do_restart(int cid, const Member &self);
  void do_snapshot(int cid, const Member &self, const json::Value &msg);
  void do_sync_request(int cid, const Member &self);

  net::Server net_;
  std::map<int, Member> members_;
  std::map<int, Room> rooms_;
  int next_room_id_ = 1;
  bool started_ = false;
  std::mt19937 rng_;             // 先手随机
  int first_seat_override_ = -1; // -1 = 随机；0/1 = 固定先手（测试用）
};

} // namespace server
