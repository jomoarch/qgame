// 第三方引擎与本项目内核的规则对拍 + AI 选着测试：
//   * scascino404/quoridor（C，third_party/quoridor）
//   * gorisanson/quoridor-ai（C++ 直译，third_party/quoridor-ai）
#include "ui/ai_adapter.hpp"

#include "quoridor_ai.hpp"

#include <QCoreApplication>

#include <algorithm>
#include <cstdio>
#include <cstring>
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

// 用内核历史重建直译版引擎局面（与 MctsAi::choose 相同映射），供规则对拍。
static bool build_qra(const Game &g, qra::Game &out) {
  const int ply = g.ply();
  const int firstSeat = (g.turn() - (ply % 2) + 2) % 2;
  qra::Game eg(true);
  eg.set_turn(1 - firstSeat);
  for (const Action &a : g.history()) {
    qra::Move m;
    if (a.type == OpType::Move)
      m = qra::Move::pawn(a.y, a.x);
    else if (a.type == OpType::Wall)
      m = a.dir == 0 ? qra::Move::horizontal_wall(a.y, a.x)
                     : qra::Move::vertical_wall(a.y, a.x);
    else
      return false;
    if (!eg.do_move(m, true))
      return false;
  }
  out = eg;
  return true;
}

// 比对规则层：直译版引擎的走子落点 / 合法墙 与内核完全一致。
static bool compare_rules_qra(const Game &g, int seat) {
  qra::Game qg;
  if (!build_qra(g, qg))
    return false;
  if (qg.pawn_index_of_turn() != 1 - seat)
    return false;

  std::vector<Pos> mine = g.legal_moves(seat);
  qg.ensure_valid_next_positions();
  std::vector<std::pair<int, int>> theirs;
  for (int r = 0; r < 9; ++r)
    for (int c = 0; c < 9; ++c)
      if (qg.validNextPositions[r * 9 + c])
        theirs.push_back({c, r});
  if (mine.size() != theirs.size()) {
    std::printf("qra pawn count mismatch seat=%d: qra=%zu mine=%zu\n", seat,
                theirs.size(), mine.size());
    return false;
  }
  for (const auto &p : theirs) {
    auto it = std::find_if(mine.begin(), mine.end(), [&](const Pos &q) {
      return q.x == p.first && q.y == p.second;
    });
    if (it == mine.end())
      return false;
    mine.erase(it);
  }

  std::vector<std::string> ewalls, mwalls;
  // 直译版引擎只有在行棋方还有墙时才把墙作为候选（与内核“没墙了”一致）
  const bool qHasWalls = qg.pawn_of_turn().numberOfLeftWalls > 0;
  for (int r = 0; r < 8 && qHasWalls; ++r) {
    for (int c = 0; c < 8; ++c) {
      if (qg.validNextWallsH[r * 8 + c] &&
          qg.test_if_exist_paths_after_horizontal_wall(r, c))
        ewalls.push_back(key(c, r, 0));
      if (qg.validNextWallsV[r * 8 + c] &&
          qg.test_if_exist_paths_after_vertical_wall(r, c))
        ewalls.push_back(key(c, r, 1));
    }
  }
  for (int x = 0; x < 8; ++x)
    for (int y = 0; y < 8; ++y)
      for (int d = 0; d < 2; ++d)
        if (g.can_place_wall(seat, x, y, d))
          mwalls.push_back(key(x, y, d));
  std::sort(ewalls.begin(), ewalls.end());
  std::sort(mwalls.begin(), mwalls.end());
  if (ewalls != mwalls) {
    std::printf("qra wall mismatch seat=%d: qra=%zu mine=%zu\n", seat,
                ewalls.size(), mwalls.size());
    return false;
  }
  return true;
}

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  // 1. 开局：3 个走子 + 128 个墙 = 131
  {
    Game g;
    qr_game eg;
    CHECK(ai::to_engine(g, 0, eg));
    CHECK(compare_rules(g, 0));
    CHECK(compare_rules_qra(g, 0));
    qr_move all[QR_MAX_MOVES];
    CHECK(qr_legal_moves(&eg, all) == 131);
    // seat 1 视角：内核 can_place_wall 要求轮到本方，先用 set_turn 换行动方
    Game g1;
    CHECK(g1.load_snapshot(g.snapshot()));
    CHECK(g1.set_turn(1));
    CHECK(compare_rules(g1, 1));
    CHECK(compare_rules_qra(g1, 1));
  }

  // 2. 随机对局 80 步逐手对拍：走子、跳跃、墙重叠/交叉/封死判定完全一致
  {
    std::mt19937 rng(20261227);
    Game g;
    for (int step = 0; step < 80 && g.status() == Status::Playing; ++step) {
      const int seat = g.turn();
      CHECK(compare_rules(g, seat));
      CHECK(compare_rules_qra(g, seat));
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

  // 4. 内核历史访问（供引擎重放）
  {
    Game g;
    CHECK(g.ply() == 0);
    CHECK(g.history().empty());
    CHECK(g.apply(0, Action::move(4, 1)));
    CHECK(g.apply(1, Action::wall(3, 3, 0)));
    CHECK(g.ply() == 2);
    CHECK(g.history().size() == 2);
    CHECK(g.history()[0].type == OpType::Move);
    CHECK(g.history()[1].type == OpType::Wall);
  }

  // 5. gorisanson/quoridor-ai 的 C++ 直译版 MCTS：选着、进度、取消与恢复
  {
    CHECK(std::strcmp(ai::level_info(0).name, "入门") == 0);
    CHECK(ai::level_info(3).rollouts == 60000);
    ai::MctsAi mcts(0); // 2500 rollouts，测试足够快
    int progressCalls = 0;
    double lastProgress = 0.0;
    bool sawMidProgress = false;
    mcts.set_progress_callback([&](double p) {
      ++progressCalls;
      lastProgress = p;
      if (p > 0.0 && p < 1.0)
        sawMidProgress = true;
    });

    // 座位 0 先手（历史为空，走开局直行启发式）
    {
      Game g;
      const auto r = mcts.choose(g, 0);
      CHECK(r.ok);
      CHECK(g.is_legal(0, r.action));
      CHECK(progressCalls > 0);
      CHECK(lastProgress == 1.0);
    }
    // 座位 1 先手 + 已放墙的中局重放：完整跑 2500 次模拟并回报中间进度
    {
      Game g;
      CHECK(g.set_turn(1));
      CHECK(g.apply(1, Action::move(4, 7)));
      CHECK(g.apply(0, Action::move(4, 1)));
      CHECK(g.apply(1, Action::wall(3, 3, 0)));
      CHECK(g.turn() == 0);
      sawMidProgress = false;
      mcts.clear_stop();
      const auto r = mcts.choose(g, 0);
      CHECK(r.ok);
      CHECK(g.is_legal(0, r.action));
      CHECK(sawMidProgress);
    }
    // 取消搜索：立即返回失败，不落子
    {
      Game g;
      mcts.stop();
      const auto r = mcts.choose(g, 0);
      CHECK(!r.ok);
      mcts.clear_stop();
    }
  }

  // 6. 搜索增强：跨步树复用、根并行预算、复用后着法仍合法
  {
    // 构造中局局面（引擎手数 >= 6，避开开局硬编码覆盖选着）
    auto make_midgame = []() {
      qra::Game g(true);
      g.set_turn(1); // 座位 0（pawn1）先走
      const int seq[][3] = {{1, 1, 4}, {1, 7, 4}, {1, 2, 4}, {1, 6, 4},
                            {1, 3, 4}, {1, 5, 4}, {2, 3, 3}, {1, 4, 4}};
      for (const auto &m : seq) {
        qra::Move mv = m[0] == 1 ? qra::Move::pawn(m[1], m[2])
                                 : qra::Move::horizontal_wall(m[1], m[2]);
        if (!g.do_move(mv, true))
          return qra::Game(true);
      }
      return g;
    };

    const int kRollouts = 1200;
    qra::AI ai(kRollouts, 0.2);
    const int K = ai.num_threads();
    CHECK(K >= 1 && K <= 4);

    qra::Game g = make_midgame();
    CHECK(g.winner == -1);
    CHECK(g.turn() >= 6);
    const qra::Move m1 = ai.choose_next_move(g, 12345u);
    CHECK(!m1.is_none());
    CHECK(g.do_move(m1, true));
    // 根并行：总模拟预算按线程均分，实际完成次数仍与档位同量级
    CHECK(ai.last_simulations() >= kRollouts);
    CHECK(ai.last_simulations() <= kRollouts + K * 50);
    CHECK(ai.last_reused_visits() == 0); // 首次建树

    // 对手应一步合法走子（根展开时所有合法走子都会成为子节点）
    qra::Game tmp = g;
    tmp.ensure_valid_next_positions();
    qra::Move reply = qra::Move::none();
    for (int r = 0; r < 9 && reply.is_none(); ++r)
      for (int c = 0; c < 9; ++c)
        if (tmp.validNextPositions[r * 9 + c]) {
          reply = qra::Move::pawn(r, c);
          break;
        }
    CHECK(!reply.is_none());
    CHECK(g.do_move(reply, true));

    const qra::Move m2 = ai.choose_next_move(g, 54321u);
    CHECK(!m2.is_none());
    CHECK(g.is_possible_next_move(m2));
    CHECK(ai.last_reused_visits() > 0); // 应命中上一步的子树
    CHECK(ai.last_simulations() >= kRollouts);

    // 换一局全新棋不应误用旧树
    qra::Game fresh(true);
    fresh.set_turn(1);
    const qra::Move m3 = ai.choose_next_move(fresh, 777u);
    CHECK(!m3.is_none());
    CHECK(ai.last_reused_visits() == 0);

    // reset 后同样从零建树
    qra::Game g2 = make_midgame();
    ai.reset();
    const qra::Move m4 = ai.choose_next_move(g2, 999u);
    CHECK(!m4.is_none());
    CHECK(ai.last_reused_visits() == 0);
    CHECK(g2.do_move(m4, true));
  }

  std::printf("test_ai_adapter: %d checks, %d failed\n", g_checks, g_fail);
  return g_fail == 0 ? 0 : 1;
}
