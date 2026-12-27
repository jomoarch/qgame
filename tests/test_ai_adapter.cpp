// 第三方引擎（third_party/quoridor）与本项目内核的规则对拍 + AI 选着测试。
#include "ui/ai_adapter.hpp"

#include <algorithm>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace quoridor;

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

static std::string key(int x, int y, int dir) {
  return std::to_string(x) + "," + std::to_string(y) + "," +
         std::to_string(dir);
}

// 比对双方走子落点与全部合法墙（不含引擎内部顺序）。
static bool compare_rules(const Game &g, int seat) {
  qr_game eg;
  if (!ai::to_engine(g, seat, eg))
    return false;
  if (eg.to_move != seat)
    return false;

  qr_pos pm[QR_MAX_PAWN_MOVES];
  const int pn = qr_pawn_moves(&eg, pm);
  std::vector<Pos> mine = g.legal_moves(seat);
  if (pn != static_cast<int>(mine.size())) {
    std::printf("pawn count mismatch seat=%d: engine=%d mine=%zu\n", seat, pn,
                mine.size());
    return false;
  }
  for (int i = 0; i < pn; ++i) {
    auto it = std::find_if(mine.begin(), mine.end(), [&](const Pos &p) {
      return p.x == pm[i].col && p.y == pm[i].row;
    });
    if (it == mine.end())
      return false;
    mine.erase(it);
  }

  std::vector<std::string> ewalls, mwalls;
  qr_move all[QR_MAX_MOVES];
  const int n = qr_legal_moves(&eg, all);
  for (int i = 0; i < n; ++i) {
    if (all[i].type == QR_MOVE_WALL)
      ewalls.push_back(key(all[i].pos.col, all[i].pos.row,
                           all[i].orient == QR_WALL_H ? 0 : 1));
  }
  for (int x = 0; x < 8; ++x) {
    for (int y = 0; y < 8; ++y) {
      for (int d = 0; d < 2; ++d) {
        if (g.can_place_wall(seat, x, y, d))
          mwalls.push_back(key(x, y, d));
      }
    }
  }
  std::sort(ewalls.begin(), ewalls.end());
  std::sort(mwalls.begin(), mwalls.end());
  if (ewalls != mwalls) {
    std::printf("wall mismatch seat=%d: engine=%zu mine=%zu\n", seat,
                ewalls.size(), mwalls.size());
    if (!ewalls.empty() && !mwalls.empty())
      std::printf("  first engine=%s mine=%s\n", ewalls[0].c_str(),
                  mwalls[0].c_str());
    return false;
  }
  return true;
}

int main() {
  // 1. 开局：3 个走子 + 128 个墙 = 131
  {
    Game g;
    qr_game eg;
    CHECK(ai::to_engine(g, 0, eg));
    CHECK(compare_rules(g, 0));
    qr_move all[QR_MAX_MOVES];
    CHECK(qr_legal_moves(&eg, all) == 131);
    // seat 1 视角：内核 can_place_wall 要求轮到本方，先用 set_turn 换行动方
    Game g1;
    CHECK(g1.load_snapshot(g.snapshot()));
    CHECK(g1.set_turn(1));
    CHECK(compare_rules(g1, 1));
  }

  // 2. 随机对局 80 步逐手对拍：走子、跳跃、墙重叠/交叉/封死判定完全一致
  {
    std::mt19937 rng(20261227);
    Game g;
    for (int step = 0; step < 80 && g.status() == Status::Playing; ++step) {
      const int seat = g.turn();
      CHECK(compare_rules(g, seat));
      std::vector<Action> legal;
      for (const Pos &p : g.legal_moves(seat))
        legal.push_back(Action::move(p.x, p.y));
      for (int x = 0; x < 8; ++x)
        for (int y = 0; y < 8; ++y)
          for (int d = 0; d < 2; ++d)
            if (g.can_place_wall(seat, x, y, d))
              legal.push_back(Action::wall(x, y, d));
      CHECK(!legal.empty());
      const Action a = legal[rng() % legal.size()];
      CHECK(g.apply(seat, a));
      // 引擎同步执行同一动作，保持局面一致
      qr_game eg;
      CHECK(ai::to_engine(g, 1 - seat, eg));
      (void)eg;
    }
  }

  // 3. AI 选着：开局与中局均返回合法着法；stop 可取消，clear_stop 可恢复
  {
    ai::EngineAi engine(42);
    engine.set_time_ms(120);
    Game g;
    auto r = engine.choose(g, 0);
    CHECK(r.ok);
    CHECK(g.is_legal(0, r.action));

    // 走一步后让引擎执另一座位
    CHECK(g.apply(0, Action::move(4, 1)));
    r = engine.choose(g, 1);
    CHECK(r.ok);
    CHECK(g.is_legal(1, r.action));

    engine.stop();
    r = engine.choose(g, 1);
    CHECK(!r.ok);
    engine.clear_stop();
    r = engine.choose(g, 1);
    CHECK(r.ok);
    CHECK(g.is_legal(1, r.action));
  }

  std::printf("test_ai_adapter: %d checks, %d failed\n", g_checks, g_fail);
  return g_fail == 0 ? 0 : 1;
}
