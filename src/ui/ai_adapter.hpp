#pragma once
// scascino404/quoridor（MIT，third_party/quoridor）与本项目内核的桥接层。
//
// 两个内核的坐标系与规则一致：(x,y) = (col,row)，座位 0 从顶行走到底行；
// 墙锚点 (x,y) ∈ [0,7]²，dir 0=横 / 1=竖；直跳优先、直跳被挡才斜跳。
// 引擎只负责选着，任何着法回到本项目内核后仍须经 Game::is_legal 复核。
#include <memory>

// 引擎头文件用 C89 的匿名 struct typedef，不能写成 `struct qr_ai` 前向声明，
// 这里直接包含（同时提供 qr_game / qr_move 的完整定义供适配与对拍使用）。
extern "C" {
#include "ai.h"
#include "quoridor.h"
}

#include "game/quoridor.hpp"

namespace ai {

struct EngineResult {
  bool ok = false;
  quoridor::Action action;
};

// 从本项目局面构造引擎局面，to_move 设为 seat。写墙后调用 qr_game_sync。
bool to_engine(const quoridor::Game &g, int seat, qr_game &out);

// 引擎着法 -> 本项目 Action（不做合法性校验）。
quoridor::Action to_action(const qr_move &m);

// 封装一个持久的引擎搜索器：置换表在构造时分配一次并跨步复用，
// 每次搜索在调用方线程阻塞执行；stop() 可在另一线程安全调用以取消搜索。
class EngineAi {
public:
  explicit EngineAi(unsigned long seed = 0);
  ~EngineAi();

  EngineAi(const EngineAi &) = delete;
  EngineAi &operator=(const EngineAi &) = delete;

  EngineResult choose(const quoridor::Game &g, int seat);
  void stop();
  void clear_stop();
  void set_time_ms(long ms);
  void set_threads(int n);

private:
  std::unique_ptr<qr_ai> ai_;
};

} // namespace ai
