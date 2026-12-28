#pragma once
// 人机引擎接入层：把外部引擎的选着统一成 AiProvider 接口。
//
// 两个内核的坐标系与规则一致：(x,y) = (col,row)：
//   * scascino404/quoridor（MIT，third_party/quoridor）：座位 0
//   从顶行走到底行，
//     墙锚点 (x,y) ∈ [0,7]²，dir 0=横 / 1=竖；直跳优先、直跳被挡才斜跳。
//   * gorisanson/quoridor-ai（MIT，third_party/quoridor-ai，已直译为 C++）：
//     pawn0 从 row8 走向 row0（对应我方座位 1），pawn1 从 row0 走向 row8
//     （对应我方座位 0）；通过重放我方 history 并设 turn = 1 - firstSeat
//     对齐回合。
// 引擎只负责选着，任何着法回到本项目内核后仍须经 Game::is_legal 复核。
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

// 引擎头文件用 C89 的匿名 struct typedef，不能写成 `struct qr_ai` 前向声明，
// 这里直接包含（同时提供 qr_game / qr_move 的完整定义供适配与对拍使用）。
extern "C" {
#include "ai.h"
#include "quoridor.h"
}

#include "game/quoridor.hpp"

namespace qra {
class AI;
}

namespace ai {

struct EngineResult {
  bool ok = false;
  quoridor::Action action;
  double progress = 1.0;
  int winRatePct = -1;
  long elapsedMs = 0;
};

// 难度档：0 入门 / 1 普通 / 2 强 / 3 大师（rollouts 与 uctConst 取自
// gorisanson/quoridor-ai README v0.3）
enum class Level { Novice = 0, Average = 1, Strong = 2, Master = 3 };
constexpr int kLevelCount = 4;
struct LevelInfo {
  const char *name;
  int rollouts;
  double uctConst;
};
const LevelInfo &level_info(int level);

// 统一引擎接口：choose 在调用方线程阻塞执行；stop 可在另一线程调用以取消搜索。
// progressCb 可能从搜索线程触发，调用方须自行投递到 UI 线程。
class AiProvider {
public:
  virtual ~AiProvider() = default;
  virtual EngineResult choose(const quoridor::Game &g, int seat) = 0;
  virtual void stop() = 0;
  virtual void clear_stop() = 0;
  void set_progress_callback(std::function<void(double)> cb) {
    progressCb_ = std::move(cb);
  }

protected:
  std::function<void(double)> progressCb_;
};

// 从本项目局面构造 C 引擎局面，to_move 设为 seat。写墙后调用 qr_game_sync。
bool to_engine(const quoridor::Game &g, int seat, qr_game &out);

// C 引擎着法 -> 本项目 Action（不做合法性校验）。
quoridor::Action to_action(const qr_move &m);

// 封装一个持久的 C 引擎搜索器：置换表在构造时分配一次并跨步复用。
class EngineAi : public AiProvider {
public:
  explicit EngineAi(unsigned long seed = 0);
  ~EngineAi() override;

  EngineAi(const EngineAi &) = delete;
  EngineAi &operator=(const EngineAi &) = delete;

  EngineResult choose(const quoridor::Game &g, int seat) override;
  void stop() override;
  void clear_stop() override;
  void set_time_ms(long ms);
  void set_threads(int n);

private:
  std::unique_ptr<qr_ai> ai_;
};

// 进程内调用 gorisanson/quoridor-ai 的 C++ 直译版（启发式 MCTS，无 Node
// 依赖）。 持有一个持久的
// qra::AI：同一盘棋连续调用会复用上一棵搜索树，根并行多线程搜索。
class MctsAi : public AiProvider {
public:
  explicit MctsAi(int level = static_cast<int>(Level::Strong));
  ~MctsAi() override;

  EngineResult choose(const quoridor::Game &g, int seat) override;
  void stop() override { stopFlag_.store(true); }
  void clear_stop() override { stopFlag_.store(false); }

  int level() const { return level_; }

private:
  std::uint32_t next_seed();

  int level_ = 0;
  int rollouts_;
  double uctConst_;
  std::unique_ptr<qra::AI> engine_;
  std::atomic<bool> stopFlag_{false};
  std::uint32_t seedBase_ = 0;
  std::uint32_t seedCounter_ = 0;
};

} // namespace ai
