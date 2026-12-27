#pragma once
// 墙棋（Quoridor，标准规则）对局内核。纯逻辑，不依赖网络 / UI / Qt。
//
// 棋盘：9×9 格，x 向右、y 向下，Range [0,8]。
// 座位 0（先手）起点 (4,0)，目标行 y=8；座位 1 起点 (4,8)，目标行 y=0。
// 每方 10 面墙。每回合二选一：移动棋子 1 格或放 1 面墙。
// 移动/跳跃规则（与对手正交相邻时，把对手所在格当作"中转格"）：
//   * 普通移动：走到四邻中未被墙挡住、且没有对手的格子；
//   * 与对手紧邻时：
//       - 直跳（优先）：对手正后方一格未越界且中间无墙，则本步只能直跳到该格；
//       - 斜落点（仅当直跳被墙或棋盘边界挡住时才允许）：对手左/右（或上/下）
//         两侧的格子，只看对手格→落点之间无墙；直跳畅通时不允许斜跳。
//       "跳回自己原位"不算走子（内核不把它列为目标，界面按撤回处理）。
// 墙占 2 格长，位置 (x,y) ∈ [0,7]²，dir: 0=横墙、1=竖墙：
//   横墙 (x,y) 挡在行 y 与 y+1 之间，跨列 x 与 x+1；
//   竖墙 (x,y) 挡在列 x 与 x+1 之间，跨行 y 与 y+1。
// 禁止把任一方完全封死（放墙后双方必须仍有到达目标行的路径）。
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "common/json.hpp"

namespace quoridor {

constexpr int kN = 9;               // 棋盘边长（格）
constexpr int kWallsPerPlayer = 10; // 每人墙数
constexpr int kWallMax = kN - 2;    // 墙坐标最大值：x,y ∈ [0, 7]

enum class Status { Playing = 0, Finished = 1 };

struct Pos {
  int x = 0;
  int y = 0;
};

enum class OpType { Move = 0, Wall = 1, Resign = 2 };

// 一次玩家操作。序列化格式（消息与内核快照共用）：
//   Move:   {"t":"m","x":目标格x,"y":目标格y}
//   Wall:   {"t":"w","x":x,"y":y,"d":dir}
//   Resign: {"t":"r"}
struct Action {
  OpType type = OpType::Move;
  int x = 0;
  int y = 0;
  int dir = 0;

  static Action move(int x, int y);
  static Action wall(int x, int y, int dir);
  static Action resign();

  json::Value to_json() const;
  static bool from_json(const json::Value &v, Action &out);
};

class Game {
public:
  Game();

  // 回到开局状态。默认座位 0 先走；需要随机先手时再调用 set_turn。
  void reset();

  // 设置当前行动方（用于随机先手 / 特殊布局）。仅对局进行中且 seat 为 0/1
  // 时生效， 返回是否设置成功；不影响其他状态。
  bool set_turn(int seat);

  // ---------------- 查询 ----------------
  Status status() const { return status_; }
  int turn() const {
    return turn_;
  } // 当前该谁行动（0/1）；结束后保持最后一手的状态
  int winner() const { return winner_; } // -1 表示尚未分胜负
  Pos pawn(int seat) const { return pawns_[static_cast<std::size_t>(seat)]; }
  int walls_left(int seat) const {
    return walls_left_[static_cast<std::size_t>(seat)];
  }
  int walls_placed(int seat) const {
    return kWallsPerPlayer - walls_left_[seat];
  }
  bool has_wall(int x, int y, int dir) const; // 越界返回 false

  // ---------------- 合法判断（不修改状态） ----------------
  // seat
  // 棋子当前全部可走目标（含直跳，或直跳被挡时的斜落点）。纯几何结果：不检查回合
  // / 是否结束， 界面可用它在任何时刻预览落点、判断能否进入"对手中转"状态。seat
  // 无效返回空。
  std::vector<Pos> legal_moves(int seat) const;
  // 某格是否是 seat 的合法移动目标（含直跳 / 直跳被挡时的斜落点）。
  bool can_move_to(int seat, int x, int y, std::string *why = nullptr) const;
  // seat 现在能否在 (x,y) 放 dir 方向的墙（含重叠/交叉/封死检查）。
  bool can_place_wall(int seat, int x, int y, int dir,
                      std::string *why = nullptr) const;
  // seat 能否执行该操作；why 非空时填充首个失败原因。
  bool is_legal(int seat, const Action &a, std::string *why = nullptr) const;

  // ---------------- 修改 ----------------
  // 校验并执行。失败时返回 false，且状态保持不变。
  bool apply(int seat, const Action &a, std::string *why = nullptr);

  // ---------------- 快照（观战 / 保存用） ----------------
  //  {"turn":0,"status":0,"winner":-1,"pawns":[[4,0],[4,8]],
  //   "walls_left":[10,10],"walls":[[x,y,dir,owner],...]}
  // walls 每项第 4 位 owner
  // 是放这面墙的座位（0/1，只用于界面区分颜色，不影响规则）。 load_snapshot
  // 也兼容旧版 3 元组 [x,y,dir]（视为无归属信息）。
  json::Value snapshot() const;
  // 解析并整体替换当前状态（先校验再替换，失败保持原状态）。空盘也可加载。
  bool load_snapshot(const json::Value &snap, std::string *why = nullptr);

  // 当前局面是否已分胜负（某方棋子到达目标行）。
  bool reached_goal(int seat) const;

  // 从开局至今的合法着法序列（供外部引擎重放；load_snapshot 会清空）。
  const std::vector<Action> &history() const { return history_; }
  int ply() const { return static_cast<int>(history_.size()); }

private:
  std::array<Pos, 2> pawns_;
  std::array<int, 2> walls_left_;
  // 位图声明为 mutable：can_place_wall
  // 会临时试放墙再恢复（内核本身非线程安全，由调用方加锁）
  mutable std::uint64_t hw_ = 0; // 横墙位图：bit(y*8+x)
  mutable std::uint64_t vw_ = 0; // 竖墙位图：bit(y*8+x)
  // 墙归属：同位置位表示该墙属于座位 1，否则属于座位
  // 0（仅快照/显示用，不参与规则）
  std::uint64_t hw1_ = 0;
  std::uint64_t vw1_ = 0;
  int turn_ = 0;
  int winner_ = -1;
  Status status_ = Status::Playing;
  std::vector<Action> history_;

  static bool inside(int x, int y) {
    return x >= 0 && x < kN && y >= 0 && y < kN;
  }
  static bool inside_wall(int x, int y) {
    return x >= 0 && x <= kN - 2 && y >= 0 && y <= kN - 2;
  }
  static std::uint64_t bit(int x, int y) {
    return std::uint64_t(1) << static_cast<unsigned>(y * 8 + x);
  }
  static int goal_row(int seat) { return seat == 0 ? kN - 1 : 0; }

  // 相邻两格之间是否被墙挡住（非相邻或越界视为挡住）。
  bool blocked(int x1, int y1, int x2, int y2) const;
  // 从 seat 的当前位置出发（忽略棋子占位）能否走到目标行。
  bool can_reach_goal(int seat) const;
  // 生成 seat 当前所有合法移动目标。
  void move_targets(int seat, std::vector<Pos> &out) const;

  // 仅几何检查（越界/重叠/交叉），不含回合与封死检查。
  bool wall_geometry_ok(int x, int y, int dir) const;
  void set_wall_raw(int x, int y, int dir);
  bool check_turn(int seat, std::string *why) const;
};

} // namespace quoridor
