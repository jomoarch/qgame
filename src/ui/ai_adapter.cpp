#include "ui/ai_adapter.hpp"

namespace ai {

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

} // namespace ai
