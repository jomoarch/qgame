#pragma once
// 客户端会话：封装一条到 GameServer
// 的连接，处理登录、大厅、房间、对局同步与角色权限。
//
// 角色与权限（需求"根据当前用户角色限制其修改棋局的权限"）：
//   * Role::Player   ——
//   房间内玩家：仅在自己的回合、且走法合法时才能改本地内核并发出操作；
//   * Role::Observer —— 观战者：任何 move/place_wall/resign/restart 调用都返回
//   false，
//                       本地内核只通过"快照 + 服务端转发的操作"被动更新；
//                       若某条远端操作无法应用（漏包/被截断）会自动请求新快照重同步。
//   * Role::None     —— 未加入房间。
//
// 线程模型：
//   * 回调可能在后台 IO
//   线程（收到网络消息时）或调用方法的线程（本地操作立即生效时）触发，
//     上层（QML 桥接）负责切换到 UI 线程。
//   * 所有公共方法 / 查询都可从任意线程调用（内部有互斥保护）。
#include <functional>
#include <memory>
#include <string>

namespace client {

enum class Role { None, Player, Observer };

class GameSession {
public:
  GameSession();
  ~GameSession();
  GameSession(const GameSession &) = delete;
  GameSession &operator=(const GameSession &) = delete;

  // ---------------- 事件回调 ----------------
  std::function<void()> on_connected; // 服务器 welcome 到达
  std::function<void(const std::string &reason)> on_disconnected;
  // 服务器推送的大厅房间列表，参数形如 {"rooms":[...],"type":"rooms"}
  std::function<void(const std::string &rooms_json)> on_rooms;
  // 房间状态更新（形如
  // {"id":1,"name":..,"role":"player","seat":0,"playing":true,
  // "players":[{"name":..,"seat":0}],"observers":[{"id":3,"name":..}]}）；
  // 离开房间 / 房间被解散时参数为空串。
  std::function<void(const std::string &room_json)> on_room;
  std::function<void()>
      on_game_start; // 新对局（含重开，先手随机），本地内核已重置
  // 我方已请求重开，服务器登记完成，正在等待对手确认。
  std::function<void()> on_restart_wait;
  // 对手请求重开（seat = 请求方座位）；我方再调用 restart()
  // 即同意，双方都同意后 会触发 on_game_start 开新一局（先手随机）。
  std::function<void(int seat)> on_restart_request;
  // 某座位的一次操作已应用到本地内核（本地自己走的也会立即触发一次）。
  std::function<void(int seat, const std::string &action_json)> on_action;
  std::function<void(const std::string &snapshot_json)>
      on_snapshot; // 观战快照已载入本地内核
  std::function<void(const std::string &message)> on_error;

  // ---------------- 连接 ----------------
  // 连接并登录（收到 welcome 后触发 on_connected）。会先静默取消旧连接。
  void connect(const std::string &host, unsigned short port,
               const std::string &name);
  // 使用上次的 host/port/name 重新连接。
  void reconnect();
  // 修改显示名：已连接时通知服务器（无需重连），服务器刷新所在房间成员与大厅列表；
  // 同时更新内部记录的名字，供之后 reconnect 使用。名称由服务器做清洗/回退。
  void rename(const std::string &name);
  // 主动断开（不触发 on_disconnected，状态立即清空）。
  void disconnect();
  bool is_connected() const;

  // ---------------- 大厅 / 房间 ----------------
  void request_rooms();
  void create_room(const std::string &room_name = {});
  void join_room(int room_id, bool as_observer);
  void leave_room();

  // ---------------- 对局操作（仅当当前为 Player 且轮到本方时生效）
  // ----------------
  bool move(int x, int y);                // 移动到 (x,y)；含跳子判定由内核完成
  bool place_wall(int x, int y, int dir); // 在 (x,y) 放墙，dir: 0=横 1=竖
  bool resign(); // 认输：单方立即生效（不必等对方，也不要求轮到自己）
  bool
  restart(); // 请求重开：单方只登记，双方都请求后才真正开新一局（先手随机）

  // ---------------- 查询 ----------------
  Role role() const;
  int seat() const;    // Player 的座位 0/1；否则 -1
  int room_id() const; // 不在房间为 0
  bool game_started() const;
  std::string snapshot_json() const; // 本地内核当前快照 JSON

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace client
