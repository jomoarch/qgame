// 墙棋内核单元测试（以及轻量 JSON 的基础行为）。
#include "game/quoridor.hpp"

#include <array>
#include <cstdio>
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

// 构造一个快照（walls: {x, y, dir} 列表）
static json::Value
make_snap(int turn, int p0x, int p0y, int p1x, int p1y, int wl0, int wl1,
          const std::vector<std::array<int, 3>> &walls = {}) {
  json::Value v = json::Value::object();
  v["turn"] = turn;
  v["status"] = 0;
  v["winner"] = -1;

  json::Value pawns = json::Value::array();
  {
    json::Value p = json::Value::array();
    p.push(p0x);
    p.push(p0y);
    pawns.push(std::move(p));
  }
  {
    json::Value p = json::Value::array();
    p.push(p1x);
    p.push(p1y);
    pawns.push(std::move(p));
  }
  v["pawns"] = std::move(pawns);

  json::Value wl = json::Value::array();
  wl.push(wl0);
  wl.push(wl1);
  v["walls_left"] = std::move(wl);

  json::Value ws = json::Value::array();
  for (const auto &w : walls) {
    json::Value a = json::Value::array();
    a.push(w[0]);
    a.push(w[1]);
    a.push(w[2]);
    ws.push(std::move(a));
  }
  v["walls"] = std::move(ws);
  return v;
}

static bool load(Game &g, const json::Value &snap) {
  std::string why;
  const bool ok = g.load_snapshot(snap, &why);
  if (!ok)
    std::printf("load_snapshot failed: %s\n", why.c_str());
  return ok;
}

int main() {
  // 1. 初始状态
  {
    Game g;
    CHECK(g.status() == Status::Playing);
    CHECK(g.turn() == 0 && g.winner() == -1);
    CHECK(g.pawn(0).x == 4 && g.pawn(0).y == 0);
    CHECK(g.pawn(1).x == 4 && g.pawn(1).y == 8);
    CHECK(g.walls_left(0) == 10 && g.walls_left(1) == 10);
  }

  // 2. 移动与回合
  {
    Game g;
    std::string why;
    CHECK(g.apply(0, Action::move(4, 1), &why));
    CHECK(g.turn() == 1);
    CHECK(!g.apply(0, Action::move(4, 2))); // 不是自己的回合
    CHECK(g.turn() == 1);
    CHECK(g.apply(1, Action::move(4, 7)));
    CHECK(g.turn() == 0);
    CHECK(g.pawn(0).y == 1 && g.pawn(1).y == 7);
    CHECK(!g.apply(0, Action::move(5, 3)));  // 非相邻
    CHECK(!g.apply(0, Action::move(0, 0)));  // 非相邻
    CHECK(!g.apply(0, Action::move(4, 3)));  // 一次两格
    CHECK(!g.apply(0, Action::move(4, -1))); // 越界
    CHECK(g.pawn(0).y == 1);                 // 失败不改状态
  }

  // 3. 墙：重叠 / 交叉 / 端点相接
  {
    Game g;
    CHECK(g.apply(0, Action::wall(3, 3, 0))); // H(3,3)
    CHECK(g.has_wall(3, 3, 0));
    CHECK(g.walls_left(0) == 9);
    CHECK(g.turn() == 1);

    CHECK(!g.can_place_wall(1, 3, 3, 0));  // 重复
    CHECK(!g.can_place_wall(1, 2, 3, 0));  // 重叠（共享列 3）
    CHECK(!g.can_place_wall(1, 4, 3, 0));  // 重叠（共享列 4）
    CHECK(g.can_place_wall(1, 1, 3, 0));   // 紧挨不重叠
    CHECK(g.can_place_wall(1, 5, 3, 0));   // 紧挨不重叠
    CHECK(!g.can_place_wall(1, 3, 3, 1));  // 十字交叉
    CHECK(g.can_place_wall(1, 4, 3, 1));   // 端点 T 形允许
    CHECK(g.can_place_wall(1, 2, 3, 1));   // 端点 T 形允许
    CHECK(g.can_place_wall(1, 3, 2, 1));   // 端点 T 形允许
    CHECK(!g.can_place_wall(1, 8, 0, 0));  // 越界
    CHECK(!g.can_place_wall(1, -1, 0, 0)); // 越界
    CHECK(!g.can_place_wall(1, 0, 8, 0));  // 越界
    CHECK(!g.can_place_wall(1, 7, 7, 2));  // 方向无效
    CHECK(g.can_place_wall(1, 7, 7, 0));   // 右下角合法

    CHECK(!g.apply(1, Action::wall(3, 3, 1))); // 交叉 → 非法，不改状态
    CHECK(g.turn() == 1 && g.walls_left(1) == 10);

    CHECK(g.apply(1, Action::wall(0, 0, 1))); // V(0,0)
    CHECK(g.turn() == 0);
    CHECK(!g.can_place_wall(0, 0, 0, 1)); // 重复
    CHECK(!g.can_place_wall(0, 0, 1, 1)); // 竖墙重叠
    CHECK(g.can_place_wall(0, 0, 2, 1));  // 相邻不重叠
    CHECK(!g.can_place_wall(0, 0, 0, 0)); // 与 V(0,0) 十字交叉
    CHECK(g.can_place_wall(0, 1, 0, 0));  // 端点 T 形
  }

  // 4. 跳跃规则（标准）：与对手正交相邻时优先直跳；只有直跳被墙或棋盘边界
  //    挡住时才允许斜落到对手两侧
  {
    Game g;
    CHECK(load(g, make_snap(0, 4, 0, 4, 1, 10, 10)));
    const std::vector<Pos> tg = g.legal_moves(0);
    auto has = [&](int x, int y) {
      for (const Pos &p : tg) {
        if (p.x == x && p.y == y)
          return true;
      }
      return false;
    };
    // 直跳畅通：只能直跳，不能斜跳
    CHECK(tg.size() == 3);
    CHECK(has(4, 2));  // 直跳
    CHECK(has(3, 0));  // 普通左移
    CHECK(has(5, 0));  // 普通右移
    CHECK(!has(4, 1)); // 对手占着，不能落子
    CHECK(!has(3, 1)); // 直跳畅通时不允许斜跳
    CHECK(!has(5, 1));
    CHECK(!has(4, 0)); // 原地不算目标
    CHECK(g.can_move_to(0, 4, 2));
    CHECK(!g.can_move_to(0, 3, 1));
    CHECK(!g.can_move_to(0, 5, 1));
    CHECK(!g.can_move_to(0, 4, 1)); // 对手占着
    std::string why;
    CHECK(g.apply(0, Action::move(4, 2), &why));
    CHECK(g.pawn(0).y == 2 && g.turn() == 1);
    // seat1 在 (4,1)、seat0 在 (4,2)：直跳 (4,3) 畅通
    // -> 普通三格 (4,0)/(3,1)/(5,1) + 直跳 1 格，共 4 格；不能斜跳到
    // (3,2)/(5,2)
    CHECK(g.legal_moves(1).size() == 4);
    CHECK(g.can_move_to(1, 4, 3));
    CHECK(!g.can_move_to(1, 3, 2));
    CHECK(!g.can_move_to(1, 5, 2));
    CHECK(g.legal_moves(5).empty()); // 无效座位
  }
  {
    // 直跳被横墙挡住：可以斜落到两侧
    Game g;
    CHECK(load(g, make_snap(0, 4, 0, 4, 1, 9, 10, {{3, 1, 0}})));
    CHECK(!g.can_move_to(0, 4, 2));
    CHECK(g.can_move_to(0, 3, 1));
    CHECK(g.can_move_to(0, 5, 1));
    CHECK(g.legal_moves(0).size() == 4);
  }
  {
    // 一侧落点被墙挡（对手格→落点 之间），另一侧仍可
    Game g;
    CHECK(load(g, make_snap(0, 4, 0, 4, 1, 8, 10, {{3, 1, 0}, {3, 0, 1}})));
    CHECK(!g.can_move_to(0, 4, 2));
    CHECK(!g.can_move_to(0, 3, 1));
    CHECK(g.can_move_to(0, 5, 1));
    CHECK(!g.can_move_to(0, 3, 0));
    CHECK(g.legal_moves(0).size() == 2);
  }
  {
    // 判定只针对"对手格→落点"这条边：自己→侧格被墙挡不影响斜到该侧
    // seat0 在 (4,3)，对手 (4,4)；H(3,4) 挡住直跳 (4,4)→(4,5)，
    // V(3,2) 挡住 (4,3)→(3,3)，但不挡 (4,4)→(3,4)
    Game g;
    CHECK(load(g, make_snap(0, 4, 3, 4, 4, 8, 10, {{3, 4, 0}, {3, 2, 1}})));
    CHECK(!g.can_move_to(0, 4, 5)); // 直跳被墙挡
    CHECK(g.can_move_to(0, 3, 4));
    CHECK(g.can_move_to(0, 5, 4));
  }
  {
    // 直跳目标越界（对手在底边）：可以斜落到两侧
    Game g;
    CHECK(load(g, make_snap(0, 4, 7, 4, 8, 10, 10)));
    CHECK(!g.can_move_to(0, 4, 8));
    CHECK(g.can_move_to(0, 3, 8));
    CHECK(g.can_move_to(0, 5, 8));
  }
  {
    // 对手在角落且唯一侧边被墙封住：没有中转落点（只剩普通移动）
    // seat0 (1,0)，对手 (0,0)；直后方越界，侧格 (0,1) 被 H(0,0) 挡住；
    // H(0,0) 同时挡住 (1,0)→(1,1)，所以只剩右移 (2,0)
    Game g;
    CHECK(load(g, make_snap(0, 1, 0, 0, 0, 9, 10, {{0, 0, 0}})));
    const std::vector<Pos> tg = g.legal_moves(0);
    CHECK(tg.size() == 1 && tg[0].x == 2 && tg[0].y == 0);
    CHECK(!g.can_move_to(0, 0, 1));
    CHECK(!g.can_move_to(0, 1, 1));
    CHECK(g.can_move_to(0, 2, 0));
  }
  {
    // 直跳被边界挡住时可斜跳，落到目标行直接获胜
    Game g;
    CHECK(load(g, make_snap(0, 4, 7, 4, 8, 10, 10)));
    CHECK(g.apply(0, Action::move(3, 8)));
    CHECK(g.status() == Status::Finished && g.winner() == 0);
  }
  {
    // 墙归属：快照写入 [x,y,dir,owner]，往返一致，旧 3 元组仍可加载
    Game g;
    CHECK(g.apply(0, Action::wall(2, 2, 0))); // 座位 0 的墙
    CHECK(g.apply(1, Action::wall(5, 5, 1))); // 座位 1 的墙
    const json::Value snap = g.snapshot();
    const json::Value &ws = snap.at("walls");
    CHECK(ws.is_array() && ws.size() == 2);
    bool seen0 = false, seen1 = false;
    for (const auto &w : ws.items()) {
      CHECK(w.size() == 4);
      if (w.at(std::size_t(0)).as_int() == 2 &&
          w.at(std::size_t(1)).as_int() == 2) {
        CHECK(w.at(std::size_t(3)).as_int() == 0);
        seen0 = true;
      }
      if (w.at(std::size_t(0)).as_int() == 5 &&
          w.at(std::size_t(1)).as_int() == 5) {
        CHECK(w.at(std::size_t(3)).as_int() == 1);
        seen1 = true;
      }
    }
    CHECK(seen0 && seen1);
    Game g2;
    std::string why;
    CHECK(g2.load_snapshot(snap, &why));
    CHECK(g2.snapshot().dump() == snap.dump());
    Game g3;
    CHECK(g3.load_snapshot(make_snap(0, 4, 0, 4, 8, 9, 10, {{2, 2, 0}}), &why));
    CHECK(g3.has_wall(2, 2, 0));
  }
  {
    // 墙归属校验：owner 越界 / 带归属的墙数超过该座位已放出的数量都被拒绝
    Game g;
    std::string why;
    auto snap_with_owner = [](int owner, int wl0, int wl1) {
      json::Value s = make_snap(0, 4, 0, 4, 8, wl0, wl1);
      json::Value walls = json::Value::array();
      json::Value w = json::Value::array();
      w.push(2);
      w.push(2);
      w.push(0);
      w.push(owner);
      walls.push(std::move(w));
      s["walls"] = std::move(walls);
      return s;
    };
    CHECK(!g.load_snapshot(snap_with_owner(2, 9, 10), &why));  // owner 越界
    CHECK(!g.load_snapshot(snap_with_owner(-1, 9, 10), &why)); // owner 越界
    CHECK(!g.load_snapshot(snap_with_owner(1, 10, 10),
                           &why)); // 座位 1 一面墙都没用却有归属 1 的墙
    CHECK(g.load_snapshot(snap_with_owner(1, 10, 9),
                          &why)); // 合法：座位 1 少了一面墙
    CHECK(g.snapshot().dump().find("[2,2,0,1]") != std::string::npos);
  }

  // 5. 禁止封死
  {
    Game g;
    // seat0 在 (0,0)，已有 H(0,0) 挡住 (0,0)/(1,0) 向下；seat1 再放 V(1,0) 会把
    // 区域 {(0,0),(1,0)} 整个封死（V(1,0) 与 H(0,0) 是允许的 T 形端点相接）。
    CHECK(load(g, make_snap(1, 0, 0, 8, 8, 9, 10, {{0, 0, 0}})));
    std::string why;
    CHECK(!g.can_place_wall(1, 1, 0, 1, &why));
    CHECK(why.find("封死") != std::string::npos);
    CHECK(!g.apply(1, Action::wall(1, 0, 1), &why));
    CHECK(g.status() == Status::Playing && g.turn() == 1);
    CHECK(!g.has_wall(1, 0, 1) && g.walls_left(1) == 10);
    CHECK(!g.can_place_wall(1, 0, 0, 1)); // V(0,0) 与 H(0,0) 十字交叉，同样不行
    CHECK(g.can_place_wall(1, 7, 7, 0));  // 不相干的墙可以放
  }

  // 6. 墙用完了
  {
    Game g;
    CHECK(load(g, make_snap(0, 4, 0, 4, 8, 0, 10)));
    std::string why;
    CHECK(!g.can_place_wall(0, 0, 0, 0, &why));
    CHECK(why.find("没有墙") != std::string::npos);
    CHECK(g.can_move_to(0, 4, 1));
  }

  // 7. 到达目标行即胜利
  {
    Game g;
    CHECK(load(g, make_snap(0, 4, 7, 4, 0, 10, 10)));
    CHECK(g.apply(0, Action::move(4, 8)));
    CHECK(g.status() == Status::Finished && g.winner() == 0);
    CHECK(!g.apply(0, Action::move(3, 8))); // 结束后不能操作
    CHECK(!g.apply(1, Action::resign()));
    CHECK(!g.apply(1, Action::move(4, 1)));
  }
  {
    Game g;
    CHECK(load(g, make_snap(1, 3, 8, 4, 1, 10, 10)));
    CHECK(g.apply(1, Action::move(4, 0)));
    CHECK(g.status() == Status::Finished && g.winner() == 1);
  }

  // 8. 认输（不要求轮到自己）
  {
    Game g;
    CHECK(g.apply(0, Action::resign()));
    CHECK(g.status() == Status::Finished && g.winner() == 1);
    CHECK(!g.apply(1, Action::resign()));
  }
  {
    Game g;
    CHECK(load(g, make_snap(1, 4, 0, 4, 8, 10, 10)));
    CHECK(g.apply(0, Action::resign()));
    CHECK(g.winner() == 1);
  }

  // 9. 快照往返
  {
    Game g;
    CHECK(g.apply(0, Action::move(4, 1)));
    CHECK(g.apply(1, Action::wall(4, 4, 1)));
    CHECK(g.apply(0, Action::wall(2, 2, 0)));
    CHECK(g.apply(1, Action::move(4, 7)));
    const json::Value snap = g.snapshot();
    const std::string s1 = snap.dump();

    Game g2;
    std::string why;
    CHECK(g2.load_snapshot(snap, &why));
    CHECK(g2.snapshot().dump() == s1);
    CHECK(g2.turn() == g.turn());
    CHECK(g2.pawn(0).x == 4 && g2.pawn(0).y == 1);
    CHECK(g2.pawn(1).x == 4 && g2.pawn(1).y == 7);
    CHECK(g2.walls_left(0) == 9 && g2.walls_left(1) == 9);
    CHECK(g2.has_wall(4, 4, 1) && g2.has_wall(2, 2, 0));

    // 重新载入后的内核继续走棋：轮到 seat0，走 (4,2)
    CHECK(g2.apply(0, Action::move(4, 2), &why));
    CHECK(g2.pawn(0).y == 2 && g2.turn() == 1);
  }

  // 10. 非法快照被整体拒绝且不破坏原状态
  {
    Game g;
    const std::string before = g.snapshot().dump();
    std::string why;
    CHECK(
        !g.load_snapshot(make_snap(2, 4, 0, 4, 8, 10, 10), &why)); // turn 越界
    CHECK(
        !g.load_snapshot(make_snap(0, 9, 0, 4, 8, 10, 10), &why)); // pawn 越界
    CHECK(!g.load_snapshot(make_snap(0, 4, 4, 4, 4, 10, 10), &why)); // 棋子重叠
    CHECK(!g.load_snapshot(make_snap(0, 4, 0, 4, 8, 11, 10),
                           &why)); // walls_left 越界
    CHECK(!g.load_snapshot(
        make_snap(0, 4, 0, 4, 8, 10, 10, {{0, 0, 0}, {0, 0, 0}}), &why));
    CHECK(!g.load_snapshot(make_snap(0, 4, 0, 4, 8, 10, 10, {{0, 0, 0}}),
                           &why)); // 总数超限
    CHECK(
        !g.load_snapshot(make_snap(0, 4, 0, 4, 8, 10, 10, {{8, 0, 0}}), &why));
    CHECK(!g.load_snapshot(json::Value::object(), &why)); // 缺字段
    CHECK(g.snapshot().dump() == before);
  }

  // 11. Action JSON 编解码
  {
    Action a;
    std::string why;
    CHECK(Action::from_json(Action::move(3, 5).to_json(), a));
    CHECK(a.type == OpType::Move && a.x == 3 && a.y == 5);
    CHECK(Action::from_json(Action::wall(1, 2, 1).to_json(), a));
    CHECK(a.type == OpType::Wall && a.x == 1 && a.y == 2 && a.dir == 1);
    CHECK(Action::from_json(Action::resign().to_json(), a));
    CHECK(a.type == OpType::Resign);

    json::Value bad;
    CHECK(json::Value::parse("{\"t\":\"m\",\"x\":1}", bad, &why));
    CHECK(!Action::from_json(bad, a));
    CHECK(json::Value::parse("{\"t\":\"z\"}", bad, &why));
    CHECK(!Action::from_json(bad, a));
    CHECK(json::Value::parse("[1,2]", bad, &why));
    CHECK(!Action::from_json(bad, a));
  }

  // 12. 轻量 JSON 基础行为
  {
    json::Value v;
    std::string err;
    CHECK(json::Value::parse("{\"a\":1,\"b\":[true,null,\"中文\"],\"c\":-2.5}",
                             v, &err));
    CHECK(v.at("a").as_int() == 1);
    CHECK(v.at("b").is_array() && v.at("b").size() == 3);
    CHECK(v.at("b").at(std::size_t(0)).as_bool() == true);
    CHECK(v.at("b").at(std::size_t(1)).is_null());
    CHECK(v.at("b").at(std::size_t(2)).as_string() == "中文");
    CHECK(v.at("c").as_double() == -2.5);
    CHECK(v.at("missing").is_null());

    json::Value v2;
    CHECK(json::Value::parse(v.dump(), v2, &err));
    CHECK(v2.dump() == v.dump());

    json::Value s = json::Value::object();
    s["x"] = "a\"b\\c\n\t中";
    json::Value s2;
    CHECK(json::Value::parse(s.dump(), s2, &err));
    CHECK(s2.at("x").as_string() == "a\"b\\c\n\t中");

    json::Value bad;
    CHECK(!json::Value::parse("{\"a\":}", bad, &err));
    CHECK(!json::Value::parse("[1,2", bad, &err));
    CHECK(!json::Value::parse("\"unterminated", bad, &err));
    CHECK(!json::Value::parse("{\"a\":1} trailing", bad, &err));
    CHECK(json::Value::parse("\"\\u4e2d\\u6587\"", bad, &err));
    CHECK(bad.as_string() == "中文");
  }

  // 9. set_turn：随机先手
  {
    Game g;
    g.reset();
    CHECK(g.turn() == 0); // reset 默认座位 0 先走
    CHECK(g.set_turn(1)); // 改成座位 1 先走
    CHECK(g.turn() == 1);
    CHECK(!g.set_turn(2) && !g.set_turn(-1));
    CHECK(g.turn() == 1);
    CHECK(!g.can_move_to(0, 4, 1)); // 座位 0 后手，还没轮到
    CHECK(g.can_move_to(1, 4, 7));
    CHECK(g.apply(1, Action::move(4, 7)));
    CHECK(g.turn() == 0);
    CHECK(g.snapshot().at("turn").as_int() == 0);

    // 先手为座位 1 时座位 0 的认输仍可单方立即生效（认输不要求轮到本方）
    CHECK(g.set_turn(1));
    CHECK(g.is_legal(0, Action::resign()));
    CHECK(g.apply(0, Action::resign()));
    CHECK(g.winner() == 1);

    // 对局结束后不可再改先手
    Game g2;
    g2.reset();
    CHECK(g2.apply(0, Action::resign()));
    CHECK(!g2.set_turn(1));
    CHECK(g2.turn() == 0);
  }

  std::printf("test_kernel: %d checks, %d failed\n", g_checks, g_fail);
  return g_fail == 0 ? 0 : 1;
}
