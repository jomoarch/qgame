#include "ui/ai_adapter.hpp"

#include <chrono>

#include "quoridor_ai.hpp"

namespace ai {

const LevelInfo &level_info(int level) {
  static const LevelInfo kLevels[kLevelCount] = {
      {"入门", 2500, 0.2},
      {"普通", 7500, 0.2},
      {"强", 20000, 0.2},
      {"大师", 60000, 0.2},
  };
  if (level < 0 || level >= kLevelCount)
    level = static_cast<int>(Level::Strong);
  return kLevels[level];
}

bool to_engine(const quoridor::Game &g, int seat, qr_game &out) {
  if (seat != 0 && seat != 1)
    return false;
  qr_game_init(&out);
  for (int s = 0; s < QR_NUM_PLAYERS; ++s) {
    const quoridor::Pos p = g.pawn(s);
    out.pawn[s].col = p.x;
    out.pawn[s].row = p.y;
    out.walls_left[s] = g.walls_left(s);
  }
  for (int x = 0; x < QR_WALL_GRID; ++x) {
    for (int y = 0; y < QR_WALL_GRID; ++y) {
      if (g.has_wall(x, y, 0))
        out.walls[x][y] = QR_WALL_H;
      else if (g.has_wall(x, y, 1))
        out.walls[x][y] = QR_WALL_V;
    }
  }
  out.to_move = seat;
  qr_game_sync(&out);
  return true;
}

quoridor::Action to_action(const qr_move &m) {
  if (m.type == QR_MOVE_PAWN)
    return quoridor::Action::move(m.pos.col, m.pos.row);
  return quoridor::Action::wall(m.pos.col, m.pos.row,
                                m.orient == QR_WALL_H ? 0 : 1);
}

EngineAi::EngineAi(unsigned long seed) : ai_(std::make_unique<qr_ai>()) {
  qr_ai_init(ai_.get(), seed);
  ai_->time_ms = 800;
  ai_->threads = 1;
}

EngineAi::~EngineAi() = default;

EngineResult EngineAi::choose(const quoridor::Game &g, int seat) {
  EngineResult res;
  qr_game eg;
  if (!to_engine(g, seat, eg))
    return res;
  qr_move m;
  if (qr_ai_choose_move(ai_.get(), &eg, &m) != 0)
    return res;
  const quoridor::Action a = to_action(m);
  if (!g.is_legal(seat, a))
    return res;
  res.ok = true;
  res.action = a;
  return res;
}

void EngineAi::stop() { qr_ai_stop(ai_.get()); }
void EngineAi::clear_stop() { qr_ai_clear_stop(ai_.get()); }
void EngineAi::set_time_ms(long ms) { ai_->time_ms = ms; }
void EngineAi::set_threads(int n) { ai_->threads = n; }

MctsAi::MctsAi(int level)
    : level_(level < 0 || level >= kLevelCount ? static_cast<int>(Level::Strong)
                                               : level) {
  const LevelInfo &info = level_info(level_);
  rollouts_ = info.rollouts;
  uctConst_ = info.uctConst;
  engine_ = std::make_unique<qra::AI>(rollouts_, uctConst_);
  seedBase_ = static_cast<std::uint32_t>(
      std::chrono::steady_clock::now().time_since_epoch().count());
}

MctsAi::~MctsAi() = default;

std::uint32_t MctsAi::next_seed() {
  seedCounter_ += 0x9E3779B9u;
  return seedBase_ + seedCounter_;
}

EngineResult MctsAi::choose(const quoridor::Game &g, int seat) {
  EngineResult res;
  if (stopFlag_.load())
    return res;

  // 把内核 history 重放进直译版引擎（与原 Node CLI 的 buildGame 完全对应）
  const int ply = g.ply();
  const int firstSeat = (g.turn() - (ply % 2) + 2) % 2;
  qra::Game eg(true);
  eg.set_turn(1 - firstSeat);
  for (const quoridor::Action &a : g.history()) {
    qra::Move m;
    if (a.type == quoridor::OpType::Move) {
      m = qra::Move::pawn(a.y, a.x);
    } else if (a.type == quoridor::OpType::Wall) {
      m = a.dir == 0 ? qra::Move::horizontal_wall(a.y, a.x)
                     : qra::Move::vertical_wall(a.y, a.x);
    } else {
      return res;
    }
    if (!eg.do_move(m, true) || eg.winner != -1)
      return res;
  }
  if (eg.pawn_index_of_turn() != 1 - seat)
    return res;

  const qra::Move mv =
      engine_->choose_next_move(eg, next_seed(), &stopFlag_, [this](double p) {
        if (progressCb_)
          progressCb_(p);
      });
  if (stopFlag_.load() || mv.is_none())
    return res;

  quoridor::Action act;
  if (mv.type == qra::MoveType::Pawn) {
    act = quoridor::Action::move(mv.col, mv.row);
  } else if (mv.type == qra::MoveType::HorizontalWall) {
    act = quoridor::Action::wall(mv.col, mv.row, 0);
  } else {
    act = quoridor::Action::wall(mv.col, mv.row, 1);
  }
  res.elapsedMs = engine_->last_elapsed_ms();
  res.winRatePct = static_cast<int>(engine_->last_win_rate() * 100);
  if (!g.is_legal(seat, act)) {
    // 兜底：原版“常见开局”启发式不看墙是否已存在，极少数局面可能给出
    // 非法墙；此时退化为内核的合法走子，避免电脑卡住。
    const std::vector<quoridor::Pos> moves = g.legal_moves(seat);
    if (moves.empty())
      return res;
    act = quoridor::Action::move(moves.front().x, moves.front().y);
  }
  res.action = act;
  res.ok = true;
  return res;
}

} // namespace ai
