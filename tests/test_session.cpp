// 集成测试：GameServer + 多个 GameSession（两名玩家 + 观战者 + 裸客户端）
// 覆盖：登录/房间大厅、开局、玩家操作同步、观战快照与后续操作同步、
//       角色权限（观战者本地与服务器两侧都拒绝）、重开、认输、离开/断线解散、重连。
#include "client/game_session.hpp"
#include "net/net.hpp"
#include "server/game_server.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using client::GameSession;
using client::Role;

static int g_fail = 0;
static int g_checks = 0;

#define CHECK(cond)                                                            \
  do {                                                                         \
    ++g_checks;                                                                \
    if (!(cond)) {                                                             \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);              \
      ++g_fail;                                                                \
    }                                                                          \
  } while (0)

// 线程安全的事件收集器
struct Recorder {
  mutable std::mutex m;
  mutable std::condition_variable cv;
  std::vector<std::string> events;

  void add(std::string e) {
    {
      std::lock_guard<std::mutex> lk(m);
      events.push_back(std::move(e));
    }
    cv.notify_all();
  }

  void clear() {
    std::lock_guard<std::mutex> lk(m);
    events.clear();
  }

  bool wait(const std::string &needle, int ms = 4000) const {
    std::unique_lock<std::mutex> lk(m);
    return cv.wait_for(lk, std::chrono::milliseconds(ms), [&] {
      for (const auto &e : events) {
        if (e.find(needle) != std::string::npos)
          return true;
      }
      return false;
    });
  }

  std::size_t count(const std::string &needle) const {
    std::lock_guard<std::mutex> lk(m);
    std::size_t n = 0;
    for (const auto &e : events) {
      if (e.find(needle) != std::string::npos)
        ++n;
    }
    return n;
  }

  void dump(const char *tag) const {
    std::lock_guard<std::mutex> lk(m);
    std::printf("--- %s (%zu events) ---\n", tag, events.size());
    for (const auto &e : events)
      std::printf("  %s\n", e.c_str());
  }
};

static void attach(GameSession &s, const std::shared_ptr<Recorder> &rec) {
  s.on_connected = [rec] { rec->add("ev connected"); };
  s.on_disconnected = [rec](const std::string &r) {
    rec->add("ev disconnected:" + r);
  };
  s.on_rooms = [rec](const std::string &j) { rec->add("ev rooms:" + j); };
  s.on_room = [rec](const std::string &j) {
    rec->add(j.empty() ? std::string("ev room:</left>") : "ev room:" + j);
  };
  s.on_game_start = [rec] { rec->add("ev game_start"); };
  s.on_restart_wait = [rec] { rec->add("ev restart_wait"); };
  s.on_restart_request = [rec](int seat) {
    rec->add("ev restart_request:" + std::to_string(seat));
  };
  s.on_action = [rec](int seat, const std::string &j) {
    rec->add("ev action:" + std::to_string(seat) + ":" + j);
  };
  s.on_snapshot = [rec](const std::string &j) { rec->add("ev snapshot:" + j); };
  s.on_error = [rec](const std::string &m) { rec->add("ev error:" + m); };
}

struct Node {
  std::shared_ptr<Recorder> rec;
  std::unique_ptr<GameSession> sess;
  std::string name;

  explicit Node(std::string n)
      : rec(std::make_shared<Recorder>()),
        sess(std::make_unique<GameSession>()), name(std::move(n)) {
    attach(*sess, rec);
  }
};

static std::string act(int seat) {
  return "ev action:" + std::to_string(seat) + ":";
}

static bool snap_eq(GameSession &a, GameSession &b) {
  return a.snapshot_json() == b.snapshot_json();
}

// 用裸 net::Client 模拟"不守规矩的客户端"（绕过 GameSession 的本地权限检查）
static void raw_observer_checks(std::uint16_t port, int room_id) {
  std::mutex m;
  std::condition_variable cv;
  bool connected = false;
  auto rec = std::make_shared<Recorder>();

  net::Client raw;
  raw.on_connected = [&] {
    {
      std::lock_guard<std::mutex> lk(m);
      connected = true;
    }
    cv.notify_all();
  };
  raw.on_message = [rec](const std::string &t) { rec->add("msg:" + t); };
  raw.connect("127.0.0.1", port);
  {
    std::unique_lock<std::mutex> lk(m);
    cv.wait_for(lk, std::chrono::seconds(4), [&] { return connected; });
  }
  CHECK(connected);
  if (!connected)
    return;

  raw.send("{\"type\":\"hello\",\"name\":\"mallory\"}");
  CHECK(rec->wait("\"type\":\"welcome\"", 3000));
  raw.send("{\"type\":\"join\",\"room\":" + std::to_string(room_id) +
           ",\"role\":\"observer\"}");
  CHECK(rec->wait("\"role\":\"observer\"", 3000));
  CHECK(rec->wait("\"type\":\"snapshot\"", 4000)); // 玩家提供的快照转发到了

  rec->clear();
  raw.send("{\"type\":\"action\",\"op\":{\"t\":\"m\",\"x\":1,\"y\":2}}");
  CHECK(rec->wait("\"type\":\"error\"", 3000)); // 服务器按角色拒绝观战者操作
  // 再发一个格式非法的操作，同样不应该被转发
  raw.send("{\"type\":\"action\",\"op\":\"oops\"}");
  CHECK(rec->wait("\"type\":\"error\"", 3000));
  raw.disconnect();
}

int main() {
  const std::uint16_t kPort = 19201;
  server::GameServer server;
  // 服务端控制台日志通过 on_activity 回调按顺序输出（这里用 Recorder 收集并断言）
  auto srvLog = std::make_shared<Recorder>();
  server.on_activity = [srvLog](const std::string &text) {
    srvLog->add(text);
  };
  std::string err;
  if (!server.start(kPort, &err)) {
    std::printf("server start failed: %s\n", err.c_str());
    return 1;
  }

  // ---------------------------------------------------------- 登录
  Node a("alice");
  a.sess->connect("127.0.0.1", kPort, "alice");
  CHECK(a.rec->wait("ev connected", 5000));
  CHECK(a.rec->wait("\"type\":\"rooms\"", 3000)); // welcome 后立即推送大厅列表
  // 服务端活动日志：连接事件（名称 + IP）
  CHECK(srvLog->wait("alice (127.0.0.1) 连接到服务器", 3000));

  Node b("bob");
  b.sess->connect("127.0.0.1", kPort, "bob");
  CHECK(b.rec->wait("ev connected", 5000));
  CHECK(srvLog->wait("bob (127.0.0.1) 连接到服务器", 3000));

  // ---------------------------------------------------------- 创建房间
  a.sess->create_room("测试房");
  CHECK(a.rec->wait("\"type\":\"room\"", 3000));
  CHECK(a.rec->wait("\"role\":\"player\"", 3000));
  CHECK(a.rec->wait("\"seat\":0", 3000));
  CHECK(a.sess->role() == Role::Player && a.sess->seat() == 0 &&
        a.sess->room_id() != 0);
  CHECK(!a.sess->game_started());

  // 大厅成员 B 应收到新房间列表
  CHECK(b.rec->wait("\"name\":\"测试房\"", 4000));

  // 只有一名玩家时不能操作
  CHECK(!a.sess->move(4, 1));
  CHECK(!a.sess->place_wall(3, 3, 0));

  // ---------------------------------------------------------- 第二名玩家加入 →
  // 开局
  const int first_room = a.sess->room_id();
  CHECK(srvLog->wait("alice 创建了房间「测试房」(#" +
                         std::to_string(first_room) + ")",
                     3000));
  b.sess->join_room(first_room, false);
  CHECK(b.rec->wait("\"role\":\"player\"", 3000));
  CHECK(b.sess->role() == Role::Player && b.sess->seat() == 1);
  CHECK(srvLog->wait("bob 加入了房间「测试房」(#" +
                         std::to_string(first_room) + ")",
                     3000));
  CHECK(srvLog->wait("房间「测试房」(#" + std::to_string(first_room) +
                         ") 对局开始，先手：",
                     3000));
  CHECK(a.rec->wait("ev game_start", 4000));
  CHECK(b.rec->wait("ev game_start", 4000));
  CHECK(a.sess->game_started() && b.sess->game_started());
  CHECK(a.rec->wait("\"name\":\"bob\"", 3000)); // A 收到成员变化后的房间状态
  CHECK(snap_eq(*a.sess, *b.sess));

  // 随机先手：开局先手可能是座位 0 或 1（先手只反映在快照的 "turn" 上）。
  // 若本局由座位 1 先走，先让它走一步，把后续固定脚本拉回"轮到座位 0"。
  const bool seat0_first =
      a.sess->snapshot_json().find("\"turn\":0") != std::string::npos;
  if (!seat0_first) {
    CHECK(a.sess->snapshot_json().find("\"turn\":1") != std::string::npos);
    CHECK(!a.sess->move(4, 1)); // 座位 0 是后手，不能先动
    a.rec->clear();
    b.rec->clear();
    CHECK(b.sess->move(4, 7));
    CHECK(a.rec->wait(act(1), 3000));
    CHECK(snap_eq(*a.sess, *b.sess));
  }

  // ---------------------------------------------------------- 玩家操作同步
  a.rec->clear();
  b.rec->clear();
  CHECK(a.sess->move(4, 1));
  CHECK(a.rec->wait(act(0), 1500)); // 本地操作立即生效
  CHECK(b.rec->wait(act(0), 4000));
  CHECK(srvLog->wait("alice 在房间「测试房」(#" +
                         std::to_string(first_room) + ") 移动棋子至 (5, 2)",
                     4000));
  CHECK(snap_eq(*a.sess, *b.sess));
  CHECK(b.sess->snapshot_json().find("\"turn\":1") != std::string::npos);

  a.rec->clear();
  b.rec->clear();
  CHECK(b.sess->place_wall(4, 4, 1));
  CHECK(a.rec->wait(act(1), 4000));
  CHECK(srvLog->wait("bob 在房间「测试房」(#" +
                         std::to_string(first_room) + ") 放置竖墙 (5, 5)",
                     4000));
  CHECK(snap_eq(*a.sess, *b.sess));
  CHECK(!b.sess->place_wall(0, 0, 0)); // 不是自己的回合

  // 非法操作在本地内核直接拒绝，不发送
  a.rec->clear();
  CHECK(!a.sess->move(4, 3));          // 一次两格
  CHECK(!a.sess->place_wall(4, 4, 1)); // 已有同位置的墙
  CHECK(a.rec->count("ev action") == 0);

  CHECK(a.sess->move(4, 2));
  CHECK(b.rec->wait(act(0), 4000));
  CHECK(snap_eq(*a.sess, *b.sess));

  // ---------------------------------------------------------- 观战者
  Node c("carol");
  c.sess->connect("127.0.0.1", kPort, "carol");
  CHECK(c.rec->wait("ev connected", 5000));
  c.rec->clear();
  c.sess->join_room(first_room, true);
  CHECK(c.rec->wait("\"role\":\"observer\"", 3000));
  CHECK(c.sess->role() == Role::Observer && c.sess->seat() == -1);
  CHECK(srvLog->wait("carol 开始观战房间「测试房」(#" +
                         std::to_string(first_room) + ")",
                     3000));
  CHECK(c.rec->wait("ev snapshot:", 4000)); // 收到了玩家提供的快照
  CHECK(c.sess->game_started());
  CHECK(snap_eq(*c.sess, *a.sess));
  CHECK(c.sess->snapshot_json().find("\"turn\":1") != std::string::npos);

  // 观战者本地无修改权限
  CHECK(!c.sess->move(4, 1));
  CHECK(!c.sess->move(4, 2));
  CHECK(!c.sess->place_wall(0, 0, 0));
  CHECK(!c.sess->resign());
  CHECK(!c.sess->restart());
  CHECK(c.sess->snapshot_json() == a.sess->snapshot_json());

  // 观战者收到后续操作并自行维护棋盘（与玩家一致）
  a.rec->clear();
  b.rec->clear();
  c.rec->clear();
  CHECK(b.sess->move(4, seat0_first ? 7 : 6));
  CHECK(a.rec->wait(act(1), 4000));
  CHECK(c.rec->wait(act(1), 4000));
  CHECK(snap_eq(*a.sess, *b.sess));
  CHECK(snap_eq(*c.sess, *b.sess));

  a.rec->clear();
  b.rec->clear();
  c.rec->clear();
  CHECK(a.sess->place_wall(0, 0, 0));
  CHECK(b.rec->wait(act(0), 4000));
  CHECK(c.rec->wait(act(0), 4000));
  CHECK(snap_eq(*a.sess, *b.sess));
  CHECK(snap_eq(*c.sess, *b.sess));

  // ---------------------------------------------------------- 服务器侧权限
  // 绕过 GameSession 的本地检查，直接以观战者身份向服务器发操作 → 服务器拒绝
  a.rec->clear();
  b.rec->clear();
  c.rec->clear();
  raw_observer_checks(kPort, first_room);
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  CHECK(a.rec->count("ev action") == 0); // 非法操作没有被转发给任何人
  CHECK(b.rec->count("ev action") == 0);
  CHECK(c.rec->count("ev action") == 0);

  // ----------------------------------------------------------
  // 重开（需双方确认）
  a.rec->clear();
  b.rec->clear();
  c.rec->clear();
  const std::string before_restart = a.sess->snapshot_json();
  CHECK(a.sess->restart()); // 单方请求：只登记不重开
  CHECK(a.rec->wait("ev restart_wait", 3000));
  CHECK(b.rec->wait("ev restart_request:0", 3000));
  CHECK(srvLog->wait("alice 在房间「测试房」(#" +
                         std::to_string(first_room) + ") 请求重开对局",
                     3000));
  CHECK(a.rec->count("ev game_start") == 0);
  CHECK(b.rec->count("ev game_start") == 0);
  CHECK(c.rec->count("ev game_start") == 0);
  CHECK(c.rec->count("ev restart_request") == 0);   // 观战者不收重开请求
  CHECK(a.sess->snapshot_json() == before_restart); // 棋盘未重置
  CHECK(!c.sess->restart());                        // 观战者不能重开

  // 对方也点重开 → 双方同意，新一局开始
  CHECK(b.sess->restart());
  CHECK(a.rec->wait("ev game_start", 3000));
  CHECK(b.rec->wait("ev game_start", 3000));
  CHECK(c.rec->wait("ev game_start", 3000));
  CHECK(snap_eq(*a.sess, *b.sess));
  CHECK(snap_eq(*c.sess, *b.sess));
  CHECK(a.sess->snapshot_json().find("\"pawns\":[[4,0],[4,8]]") !=
        std::string::npos);
  CHECK(a.sess->snapshot_json().find("\"walls\":[]") != std::string::npos);
  // 新一局先手是随机的座位（0 或 1）
  const std::string rs = a.sess->snapshot_json();
  CHECK(rs.find("\"turn\":0") != std::string::npos ||
        rs.find("\"turn\":1") != std::string::npos);
  // 再请求一次重开仍需双方确认（上一局投票已清空）：A 单独请求不重开
  a.rec->clear();
  b.rec->clear();
  c.rec->clear();
  CHECK(a.sess->restart());
  CHECK(a.rec->wait("ev restart_wait", 3000));
  CHECK(b.rec->wait("ev restart_request:0", 3000));
  CHECK(a.rec->count("ev game_start") == 0 &&
        b.rec->count("ev game_start") == 0);

  // ---------------------------------------------------------- 认输
  a.rec->clear();
  b.rec->clear();
  c.rec->clear();
  CHECK(a.sess->resign());
  CHECK(a.rec->wait(act(0), 1500));
  CHECK(b.rec->wait(act(0), 4000));
  CHECK(c.rec->wait(act(0), 4000));
  CHECK(srvLog->wait("alice 在房间「测试房」(#" +
                         std::to_string(first_room) + ") 认输",
                     4000));
  CHECK(snap_eq(*b.sess, *c.sess));
  CHECK(b.sess->snapshot_json().find("\"status\":1") != std::string::npos);
  CHECK(b.sess->snapshot_json().find("\"winner\":1") != std::string::npos);
  CHECK(!a.sess->move(4, 1)); // 对局结束后不能再操作

  // ---------------------------------------------------------- 玩家离开 →
  // 房间解散
  a.rec->clear();
  b.rec->clear();
  c.rec->clear();
  b.sess->leave_room();
  CHECK(b.rec->wait("ev room:</left>", 3000)); // 离开者收到 left
  CHECK(a.rec->wait("ev room:</left>", 3000)); // 其他人收到 room_closed
  CHECK(c.rec->wait("ev room:</left>", 3000));
  CHECK(srvLog->wait("bob 离开了房间「测试房」(#" +
                         std::to_string(first_room) + ")，房间已解散",
                     3000));
  CHECK(a.sess->role() == Role::None && a.sess->room_id() == 0);
  CHECK(b.sess->role() == Role::None && b.sess->room_id() == 0);
  CHECK(c.sess->role() == Role::None && c.sess->room_id() == 0);
  CHECK(a.sess->snapshot_json().find("\"pawns\":[[4,0],[4,8]]") !=
        std::string::npos);

  // ----------------------------------------------------------
  // 再开一局，然后断线解散
  a.rec->clear();
  b.rec->clear();
  a.sess->create_room("第二局");
  CHECK(a.rec->wait("\"name\":\"第二局\"", 3000));
  const int second_room = a.sess->room_id();
  CHECK(second_room != 0 && second_room != first_room);

  b.rec->clear();
  b.sess->join_room(second_room, false);
  CHECK(b.rec->wait("ev game_start", 4000));
  CHECK(a.rec->wait("ev game_start", 4000));

  // ---------------------------------------------------------- 改名（无需重连）
  a.rec->clear();
  b.rec->clear();
  a.sess->rename("alice新名");
  CHECK(b.rec->wait("\"name\":\"alice新名\"",
                    3000)); // 同房间成员收到刷新后的房间状态
  CHECK(a.rec->wait("ev room:", 3000));
  CHECK(a.rec->count("ev disconnected") == 0 &&
        b.rec->count("ev disconnected") == 0);
  a.rec->clear();
  b.rec->clear();
  a.sess->rename("   "); // 空名字被服务器回退为 玩家<id>
  CHECK(b.rec->wait("\"name\":\"玩家", 3000));
  CHECK(a.rec->wait("ev room:", 3000));
  CHECK(a.sess->room_id() == second_room && b.sess->room_id() == second_room);

  // B 断线（不调用 leave_room）→ 服务器解散房间并通知 A
  a.rec->clear();
  b.sess->disconnect();
  CHECK(b.sess->role() == Role::None);
  CHECK(a.rec->wait("ev room:</left>", 4000));
  CHECK(srvLog->wait("bob (127.0.0.1) 断开了与服务器的连接", 4000));
  CHECK(srvLog->wait("bob 离开了房间「第二局」(#" +
                         std::to_string(second_room) + ")（掉线），房间已解散",
                     4000));
  CHECK(a.sess->role() == Role::None && a.sess->room_id() == 0);

  // ---------------------------------------------------------- 重连
  a.rec->clear();
  a.sess->connect("127.0.0.1", kPort, "alice2");
  CHECK(a.rec->wait("ev connected", 5000));
  CHECK(a.sess->role() == Role::None && a.sess->room_id() == 0);
  a.sess->create_room("重连后");
  CHECK(a.rec->wait("\"name\":\"重连后\"", 3000));
  CHECK(a.sess->room_id() != 0);

  // 主动断开不触发 on_disconnected，但本地状态立刻清空
  a.rec->clear();
  a.sess->disconnect();
  CHECK(a.sess->role() == Role::None && !a.sess->is_connected());
  CHECK(a.rec->count("ev disconnected") == 0);

  // ---------------------------------------------------------- 先手随机 /
  // 固定覆盖
  a.sess->connect("127.0.0.1", kPort, "alice3");
  CHECK(a.rec->wait("ev connected", 5000));
  a.sess->create_room("先手测试");
  CHECK(a.rec->wait("\"name\":\"先手测试\"", 3000));
  Node b2("bob2");
  b2.sess->connect("127.0.0.1", kPort, "bob2");
  CHECK(b2.rec->wait("ev connected", 5000));
  b2.sess->join_room(a.sess->room_id(), false);
  CHECK(b2.rec->wait("ev game_start", 4000));
  CHECK(a.rec->wait("ev game_start", 4000));

  auto turn_of = [](const GameSession &s) {
    return s.snapshot_json().find("\"turn\":1") != std::string::npos ? 1 : 0;
  };

  // 固定先手：0
  server.set_first_seat_override(0);
  a.rec->clear();
  b2.rec->clear();
  CHECK(a.sess->restart());
  CHECK(b2.sess->restart());
  CHECK(a.rec->wait("ev game_start", 3000));
  CHECK(b2.rec->wait("ev game_start", 3000));
  CHECK(turn_of(*a.sess) == 0 && turn_of(*b2.sess) == 0);
  CHECK(a.sess->snapshot_json() == b2.sess->snapshot_json());

  // 固定先手：1
  server.set_first_seat_override(1);
  a.rec->clear();
  b2.rec->clear();
  CHECK(a.sess->restart());
  CHECK(b2.sess->restart());
  CHECK(a.rec->wait("ev game_start", 3000));
  CHECK(b2.rec->wait("ev game_start", 3000));
  CHECK(turn_of(*a.sess) == 1 && turn_of(*b2.sess) == 1);
  CHECK(a.sess->snapshot_json() == b2.sess->snapshot_json());

  // 恢复随机：连续多局，先手 0/1 都应出现（40 局全同概率约 2^-39）
  server.set_first_seat_override(-1);
  int n0 = 0;
  int n1 = 0;
  for (int i = 0; i < 40; ++i) {
    a.rec->clear();
    b2.rec->clear();
    CHECK(a.sess->restart());
    CHECK(b2.sess->restart());
    if (!a.rec->wait("ev game_start", 3000) ||
        !b2.rec->wait("ev game_start", 3000))
      break;
    CHECK(a.sess->snapshot_json() == b2.sess->snapshot_json());
    const int t = turn_of(*a.sess);
    CHECK(t == turn_of(*b2.sess));
    t == 0 ? ++n0 : ++n1;
  }
  CHECK(n0 > 0 && n1 > 0);
  std::printf("first-seat over 40 random rounds: seat0=%d seat1=%d\n", n0, n1);

  // ---------------------------------------------------------- 观战者主动退出 /
  // 活动消息
  Node d("dave");
  d.sess->connect("127.0.0.1", kPort, "dave");
  CHECK(d.rec->wait("ev connected", 5000));
  const int last_room = a.sess->room_id();
  d.sess->join_room(last_room, true);
  CHECK(srvLog->wait("dave 开始观战房间「先手测试」(#" +
                         std::to_string(last_room) + ")",
                     4000));
  CHECK(d.rec->wait("ev snapshot:", 4000));
  d.sess->leave_room();
  CHECK(d.rec->wait("ev room:</left>", 3000));
  CHECK(srvLog->wait("dave 退出了房间「先手测试」(#" +
                         std::to_string(last_room) + ") 的观战",
                     4000));
  d.sess->disconnect();
  CHECK(srvLog->wait("dave (127.0.0.1) 断开了与服务器的连接", 4000));

  std::printf("test_session: %d checks, %d failed\n", g_checks, g_fail);
  if (g_fail > 0) {
    a.rec->dump("alice");
    b.rec->dump("bob");
    c.rec->dump("carol");
  }
  return g_fail == 0 ? 0 : 1;
}
