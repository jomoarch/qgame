#include "game/quoridor.hpp"

#include <cstddef>
#include <utility>

namespace quoridor {

// ---------------------------------------------------------------- Action

Action Action::move(int x, int y) {
  Action a;
  a.type = OpType::Move;
  a.x = x;
  a.y = y;
  return a;
}

Action Action::wall(int x, int y, int dir) {
  Action a;
  a.type = OpType::Wall;
  a.x = x;
  a.y = y;
  a.dir = dir;
  return a;
}

Action Action::resign() {
  Action a;
  a.type = OpType::Resign;
  return a;
}

json::Value Action::to_json() const {
  json::Value v = json::Value::object();
  switch (type) {
  case OpType::Move:
    v["t"] = "m";
    v["x"] = x;
    v["y"] = y;
    break;
  case OpType::Wall:
    v["t"] = "w";
    v["x"] = x;
    v["y"] = y;
    v["d"] = dir;
    break;
  case OpType::Resign:
    v["t"] = "r";
    break;
  }
  return v;
}

bool Action::from_json(const json::Value &v, Action &out) {
  if (!v.is_object())
    return false;
  const std::string &t = v.at("t").as_string();
  if (t == "m") {
    if (!v.at("x").is_number() || !v.at("y").is_number())
      return false;
    out = Action::move(static_cast<int>(v.at("x").as_int()),
                       static_cast<int>(v.at("y").as_int()));
    return true;
  }
  if (t == "w") {
    if (!v.at("x").is_number() || !v.at("y").is_number() ||
        !v.at("d").is_number())
      return false;
    out = Action::wall(static_cast<int>(v.at("x").as_int()),
                       static_cast<int>(v.at("y").as_int()),
                       static_cast<int>(v.at("d").as_int()));
    return true;
  }
  if (t == "r") {
    out = Action::resign();
    return true;
  }
  return false;
}

// ---------------------------------------------------------------- Game

Game::Game() { reset(); }

void Game::reset() {
  pawns_[0] = {4, 0};
  pawns_[1] = {4, 8};
  walls_left_[0] = kWallsPerPlayer;
  walls_left_[1] = kWallsPerPlayer;
  hw_ = 0;
  vw_ = 0;
  hw1_ = 0;
  vw1_ = 0;
  turn_ = 0;
  winner_ = -1;
  status_ = Status::Playing;
  history_.clear();
}

bool Game::set_turn(int seat) {
  if (seat != 0 && seat != 1)
    return false;
  if (status_ != Status::Playing)
    return false;
  turn_ = seat;
  return true;
}

bool Game::has_wall(int x, int y, int dir) const {
  if (!inside_wall(x, y))
    return false;
  if (dir == 0)
    return (hw_ & bit(x, y)) != 0;
  if (dir == 1)
    return (vw_ & bit(x, y)) != 0;
  return false;
}

bool Game::blocked(int x1, int y1, int x2, int y2) const {
  const int dx = x2 - x1;
  const int dy = y2 - y1;
  if (dx == 0 &&
      dy == 1) { // 向下：横墙挡在 (x1,y1)-(x1,y1+1)，墙位 (x1,y1) 或 (x1-1,y1)
    if (has_wall(x1, y1, 0))
      return true;
    if (x1 > 0 && has_wall(x1 - 1, y1, 0))
      return true;
    return false;
  }
  if (dx == 0 && dy == -1) { // 向上：墙位 (x1,y1-1) 或 (x1-1,y1-1)
    if (has_wall(x1, y1 - 1, 0))
      return true;
    if (x1 > 0 && has_wall(x1 - 1, y1 - 1, 0))
      return true;
    return false;
  }
  if (dx == 1 &&
      dy == 0) { // 向右：竖墙挡在 (x1,y1)-(x1+1,y1)，墙位 (x1,y1) 或 (x1,y1-1)
    if (has_wall(x1, y1, 1))
      return true;
    if (y1 > 0 && has_wall(x1, y1 - 1, 1))
      return true;
    return false;
  }
  if (dx == -1 && dy == 0) { // 向左：墙位 (x1-1,y1) 或 (x1-1,y1-1)
    if (has_wall(x1 - 1, y1, 1))
      return true;
    if (y1 > 0 && has_wall(x1 - 1, y1 - 1, 1))
      return true;
    return false;
  }
  return true; // 非相邻（或原地）视为走不过去
}

bool Game::can_reach_goal(int seat) const {
  const int goal = goal_row(seat);
  const Pos start = pawns_[static_cast<std::size_t>(seat)];
  bool vis[kN][kN] = {};
  int qx[kN * kN];
  int qy[kN * kN];
  int head = 0;
  int tail = 0;
  vis[start.y][start.x] = true;
  qx[tail] = start.x;
  qy[tail] = start.y;
  ++tail;
  static const int DX[4] = {0, 0, -1, 1};
  static const int DY[4] = {-1, 1, 0, 0};
  while (head < tail) {
    const int x = qx[head];
    const int y = qy[head];
    ++head;
    if (y == goal)
      return true;
    for (int k = 0; k < 4; ++k) {
      const int nx = x + DX[k];
      const int ny = y + DY[k];
      if (!inside(nx, ny) || vis[ny][nx])
        continue;
      if (blocked(x, y, nx, ny))
        continue;
      vis[ny][nx] = true;
      qx[tail] = nx;
      qy[tail] = ny;
      ++tail;
    }
  }
  return false;
}

void Game::move_targets(int seat, std::vector<Pos> &out) const {
  const Pos me = pawns_[static_cast<std::size_t>(seat)];
  const Pos opp = pawns_[static_cast<std::size_t>(1 - seat)];
  static const int D[4][2] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};

  for (const auto &d : D) {
    const int tx = me.x + d[0];
    const int ty = me.y + d[1];
    if (!inside(tx, ty))
      continue;
    if (blocked(me.x, me.y, tx, ty))
      continue;

    if (tx != opp.x || ty != opp.y) {
      out.push_back({tx, ty});
      continue;
    }

    // 与对手正交相邻：把对手所在格当中转格，可以一步到达对手周围的可走落点。
    // 落点是否可达只看"对手格 → 落点"这一条边（中间的 P→O 边因相邻已通）。
    // 1) 直跳：越过对手落到正后方一格
    const int jx = tx + d[0];
    const int jy = ty + d[1];
    if (inside(jx, jy) && !blocked(tx, ty, jx, jy))
      out.push_back({jx, jy});

    // 2) 两侧落点：任何时候都允许（不再要求直跳先被挡住）
    const int P[2][2] = {{-d[1], d[0]}, {d[1], -d[0]}};
    for (const auto &p : P) {
      const int sx = tx + p[0];
      const int sy = ty + p[1];
      if (!inside(sx, sy))
        continue;
      if (sx == me.x && sy == me.y)
        continue; // 跳回原位不算走子（界面按撤回处理）
      if (blocked(tx, ty, sx, sy))
        continue;
      out.push_back({sx, sy});
    }
  }
}

std::vector<Pos> Game::legal_moves(int seat) const {
  std::vector<Pos> out;
  if (seat != 0 && seat != 1)
    return out;
  out.reserve(8);
  move_targets(seat, out);
  return out;
}

bool Game::can_move_to(int seat, int x, int y, std::string *why) const {
  auto fail = [&](const char *m) {
    if (why)
      *why = m;
    return false;
  };
  if (seat != 0 && seat != 1)
    return fail("座位无效");
  if (status_ == Status::Finished)
    return fail("对局已结束");
  if (seat != turn_)
    return fail("还没轮到你");
  if (!inside(x, y))
    return fail("目标格越界");
  std::vector<Pos> targets;
  targets.reserve(8);
  move_targets(seat, targets);
  for (const Pos &p : targets) {
    if (p.x == x && p.y == y)
      return true;
  }
  return fail("不能移动到该格");
}

bool Game::wall_geometry_ok(int x, int y, int dir) const {
  if (!inside_wall(x, y))
    return false;
  if (dir == 0) {
    // 同向墙跨 2 列：x-1 / x / x+1 同 y 的横墙都会共享格边
    if (has_wall(x, y, 0))
      return false;
    if (x > 0 && has_wall(x - 1, y, 0))
      return false;
    if (x < kWallMax && has_wall(x + 1, y, 0))
      return false;
    // 十字交叉：横墙 (x,y) 与竖墙 (x,y) 在中点相交（端点相接的 T/L 形允许）
    if (has_wall(x, y, 1))
      return false;
  } else if (dir == 1) {
    if (has_wall(x, y, 1))
      return false;
    if (y > 0 && has_wall(x, y - 1, 1))
      return false;
    if (y < kWallMax && has_wall(x, y + 1, 1))
      return false;
    if (has_wall(x, y, 0))
      return false;
  } else {
    return false;
  }
  return true;
}

void Game::set_wall_raw(int x, int y, int dir) {
  if (dir == 0)
    hw_ |= bit(x, y);
  else
    vw_ |= bit(x, y);
}

bool Game::can_place_wall(int seat, int x, int y, int dir,
                          std::string *why) const {
  auto fail = [&](const char *m) {
    if (why)
      *why = m;
    return false;
  };
  if (seat != 0 && seat != 1)
    return fail("座位无效");
  if (status_ == Status::Finished)
    return fail("对局已结束");
  if (seat != turn_)
    return fail("还没轮到你");
  if (walls_left_[static_cast<std::size_t>(seat)] <= 0)
    return fail("已经没有墙了");
  if (!inside_wall(x, y))
    return fail("墙位置越界");
  if (!wall_geometry_ok(x, y, dir))
    return fail("与已有墙重叠或交叉");

  // 试放这面墙检查双方连通性，随后恢复（所以位图是 mutable）
  const std::uint64_t flag = bit(x, y);
  if (dir == 0)
    hw_ |= flag;
  else
    vw_ |= flag;
  const bool ok = can_reach_goal(0) && can_reach_goal(1);
  if (dir == 0)
    hw_ &= ~flag;
  else
    vw_ &= ~flag;
  if (!ok)
    return fail("不能把任一方封死");
  return true;
}

bool Game::is_legal(int seat, const Action &a, std::string *why) const {
  switch (a.type) {
  case OpType::Move:
    return can_move_to(seat, a.x, a.y, why);
  case OpType::Wall:
    return can_place_wall(seat, a.x, a.y, a.dir, why);
  case OpType::Resign:
    if (seat != 0 && seat != 1) {
      if (why)
        *why = "座位无效";
      return false;
    }
    if (status_ == Status::Finished) {
      if (why)
        *why = "对局已结束";
      return false;
    }
    return true;
  }
  if (why)
    *why = "未知操作";
  return false;
}

bool Game::apply(int seat, const Action &a, std::string *why) {
  if (!is_legal(seat, a, why))
    return false;
  switch (a.type) {
  case OpType::Move:
    pawns_[static_cast<std::size_t>(seat)] = {a.x, a.y};
    history_.push_back(a);
    if (a.y == goal_row(seat)) {
      status_ = Status::Finished;
      winner_ = seat;
      turn_ = seat;
    } else {
      turn_ = 1 - seat;
    }
    break;
  case OpType::Wall: {
    set_wall_raw(a.x, a.y, a.dir);
    const std::uint64_t wb = bit(a.x, a.y);
    // 记录墙的归属（仅快照/显示用）
    if (a.dir == 0) {
      if (seat == 1)
        hw1_ |= wb;
      else
        hw1_ &= ~wb;
    } else {
      if (seat == 1)
        vw1_ |= wb;
      else
        vw1_ &= ~wb;
    }
    --walls_left_[static_cast<std::size_t>(seat)];
    history_.push_back(a);
    turn_ = 1 - seat;
    break;
  }
  case OpType::Resign:
    history_.push_back(a);
    status_ = Status::Finished;
    winner_ = 1 - seat;
    break;
  }
  return true;
}

bool Game::reached_goal(int seat) const {
  if (seat != 0 && seat != 1)
    return false;
  return pawns_[static_cast<std::size_t>(seat)].y == goal_row(seat);
}

// ---------------------------------------------------------------- 快照

json::Value Game::snapshot() const {
  json::Value v = json::Value::object();
  v["turn"] = turn_;
  v["status"] = status_ == Status::Finished ? 1 : 0;
  v["winner"] = winner_;

  json::Value pawns = json::Value::array();
  for (int s = 0; s < 2; ++s) {
    json::Value p = json::Value::array();
    p.push(pawns_[static_cast<std::size_t>(s)].x);
    p.push(pawns_[static_cast<std::size_t>(s)].y);
    pawns.push(std::move(p));
  }
  v["pawns"] = std::move(pawns);

  json::Value wl = json::Value::array();
  wl.push(walls_left_[0]);
  wl.push(walls_left_[1]);
  v["walls_left"] = std::move(wl);

  json::Value walls = json::Value::array();
  for (int y = 0; y <= kWallMax; ++y) {
    for (int x = 0; x <= kWallMax; ++x) {
      for (int d = 0; d < 2; ++d) {
        if (has_wall(x, y, d)) {
          const bool by1 = ((d == 0 ? hw1_ : vw1_) & bit(x, y)) != 0;
          json::Value w = json::Value::array();
          w.push(x);
          w.push(y);
          w.push(d);
          w.push(by1 ? 1 : 0);
          walls.push(std::move(w));
        }
      }
    }
  }
  v["walls"] = std::move(walls);
  return v;
}

bool Game::load_snapshot(const json::Value &snap, std::string *why) {
  auto fail = [&](const std::string &m) {
    if (why)
      *why = m;
    return false;
  };
  if (!snap.is_object())
    return fail("快照不是对象");

  Game g; // 空盘临时对象，校验完成后整体替换

  const long long turn = snap.at("turn").as_int(-1);
  if (turn != 0 && turn != 1)
    return fail("turn 无效");
  const long long status = snap.at("status").as_int(-1);
  if (status != 0 && status != 1)
    return fail("status 无效");
  const long long winner = snap.at("winner").as_int(-2);
  if (status == 0 && winner != -1)
    return fail("winner 与 status 不一致");
  if (status == 1 && winner != 0 && winner != 1)
    return fail("winner 无效");

  const json::Value &pawns = snap.at("pawns");
  if (!pawns.is_array() || pawns.size() != 2)
    return fail("pawns 无效");
  for (int s = 0; s < 2; ++s) {
    const json::Value &p = pawns.at(static_cast<std::size_t>(s));
    if (!p.is_array() || p.size() != 2)
      return fail("pawn 项无效");
    const int x = static_cast<int>(p.at(std::size_t(0)).as_int(-1));
    const int y = static_cast<int>(p.at(std::size_t(1)).as_int(-1));
    if (!inside(x, y))
      return fail("pawn 越界");
    g.pawns_[static_cast<std::size_t>(s)] = {x, y};
  }
  if (g.pawns_[0].x == g.pawns_[1].x && g.pawns_[0].y == g.pawns_[1].y)
    return fail("棋子重叠");

  const json::Value &wl = snap.at("walls_left");
  if (!wl.is_array() || wl.size() != 2)
    return fail("walls_left 无效");
  for (int s = 0; s < 2; ++s) {
    const long long n = wl.at(static_cast<std::size_t>(s)).as_int(-1);
    if (n < 0 || n > kWallsPerPlayer)
      return fail("walls_left 越界");
    g.walls_left_[static_cast<std::size_t>(s)] = static_cast<int>(n);
  }

  g.hw_ = 0;
  g.vw_ = 0;
  g.hw1_ = 0;
  g.vw1_ = 0;
  int wall_count = 0;
  int owned[2] = {0, 0};
  const json::Value &walls = snap.at("walls");
  if (!walls.is_array())
    return fail("walls 无效");
  for (const json::Value &w : walls.items()) {
    // 4 元组 [x,y,dir,owner] 为本版格式；3 元组 [x,y,dir]
    // 为旧格式（无归属，按座位 0 显示）
    if (!w.is_array() || (w.size() != 3 && w.size() != 4))
      return fail("wall 项无效");
    const int x = static_cast<int>(w.at(std::size_t(0)).as_int(-1));
    const int y = static_cast<int>(w.at(std::size_t(1)).as_int(-1));
    const int d = static_cast<int>(w.at(std::size_t(2)).as_int(-1));
    if (!g.wall_geometry_ok(x, y, d))
      return fail("墙重叠或交叉");
    g.set_wall_raw(x, y, d);
    if (w.size() == 4) {
      const long long owner = w.at(std::size_t(3)).as_int(-1);
      if (owner != 0 && owner != 1)
        return fail("墙归属无效");
      if (owner == 1) {
        if (d == 0)
          g.hw1_ |= bit(x, y);
        else
          g.vw1_ |= bit(x, y);
      }
      ++owned[static_cast<std::size_t>(owner)];
    }
    ++wall_count;
  }
  // 不能出现"已放的墙 +
  // 剩余墙数"超过初始总墙数（允许小于，便于手工摆放残局快照）
  if (wall_count + g.walls_left_[0] + g.walls_left_[1] > 2 * kWallsPerPlayer)
    return fail("墙数量与剩余墙数不一致");
  // 带归属的墙不能超过该座位已放出的数量
  for (int s = 0; s < 2; ++s) {
    if (owned[s] > kWallsPerPlayer - g.walls_left_[static_cast<std::size_t>(s)])
      return fail("墙归属数量与剩余墙数不一致");
  }

  g.turn_ = static_cast<int>(turn);
  g.status_ = status == 0 ? Status::Playing : Status::Finished;
  g.winner_ = static_cast<int>(winner);
  g.history_.clear();
  *this = std::move(g);
  return true;
}

} // namespace quoridor
