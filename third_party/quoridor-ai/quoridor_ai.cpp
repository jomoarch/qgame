#include "quoridor_ai.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace qra {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

inline int i9(int r, int c) { return r * 9 + c; }
inline int i8(int r, int c) { return r * 8 + c; }
// openWays 的两张表尺寸不同：upDown 是 8 行 × 9 列，leftRight 是 9 行 × 8 列
inline int iud(int r, int c) { return r * 9 + c; }
inline int ilr(int r, int c) { return r * 8 + c; }

struct Dir {
  int dr;
  int dc;
};
constexpr Dir kUp{-1, 0};
constexpr Dir kDown{1, 0};
constexpr Dir kLeft{0, -1};
constexpr Dir kRight{0, 1};

} // namespace

// ---------------------------------------------------------------- Rng

std::uint32_t Rng::next_u32() {
  state_ += 0x6D2B79F5u;
  std::uint32_t t = state_;
  t = (t ^ (t >> 15)) * (t | 1u);
  t ^= t + ((t ^ (t >> 7)) * (t | 61u));
  return t ^ (t >> 14);
}

double Rng::next_double() {
  return static_cast<double>(next_u32()) / 4294967296.0;
}

int Rng::random_index(int n) {
  return static_cast<int>(std::floor(next_double() * n));
}

// ---------------------------------------------------------------- Game

Game::Game(bool isHumanPlayerFirst) {
  board = Board{};
  winner = -1;
  turn_ = 0;

  // pawn0：light-colored（JS 里 isHumanSide / 起点 row8、目标 row0）
  Pawn &p0 = board.pawns[0];
  Pawn &p1 = board.pawns[1];
  p0.index = 0;
  p1.index = 1;
  p0.numberOfLeftWalls = 10;
  p1.numberOfLeftWalls = 10;
  if (isHumanPlayerFirst) {
    p0.isHumanSide = true;
    p0.isHumanPlayer = true;
    p0.position = {8, 4};
    p0.goalRow = 0;
    p1.isHumanSide = false;
    p1.isHumanPlayer = false;
    p1.position = {0, 4};
    p1.goalRow = 8;
  } else {
    p0.isHumanSide = false;
    p0.isHumanPlayer = false;
    p0.position = {0, 4};
    p0.goalRow = 8;
    p1.isHumanSide = true;
    p1.isHumanPlayer = true;
    p1.position = {8, 4};
    p1.goalRow = 0;
  }

  for (int i = 0; i < kW * kW; ++i) {
    validNextWallsH[i] = 1;
    validNextWallsV[i] = 1;
    probableNextWallsH[i] = 0;
    probableNextWallsV[i] = 0;
    probableValidNextWallsH[i] = 0;
    probableValidNextWallsV[i] = 0;
  }
  probableValidNextWallsUpdated = false;
  for (int i = 0; i < kW * kN; ++i)
    openWaysUD[i] = 1;
  for (int i = 0; i < kN * kW; ++i)
    openWaysLR[i] = 1;
  for (int i = 0; i < kN * kN; ++i)
    validNextPositions[i] = 0;
  validNextPositionsUpdated = false;
}

Game Game::clone(const Game &g) {
  Game c = g;
  std::memset(c.probableValidNextWallsH, 0, sizeof(c.probableValidNextWallsH));
  std::memset(c.probableValidNextWallsV, 0, sizeof(c.probableValidNextWallsV));
  c.probableValidNextWallsUpdated = false;
  return c;
}

bool Game::same_position(const Game &o) const {
  if (turn_ != o.turn_ || winner != o.winner)
    return false;
  for (int i = 0; i < 2; ++i) {
    if (board.pawns[i].position.row != o.board.pawns[i].position.row ||
        board.pawns[i].position.col != o.board.pawns[i].position.col ||
        board.pawns[i].numberOfLeftWalls != o.board.pawns[i].numberOfLeftWalls)
      return false;
  }
  return std::memcmp(board.wallsH, o.board.wallsH, sizeof(board.wallsH)) == 0 &&
         std::memcmp(board.wallsV, o.board.wallsV, sizeof(board.wallsV)) == 0;
}

void Game::set_turn(int t) {
  turn_ = t;
  validNextPositionsUpdated = false;
  probableValidNextWallsUpdated = false;
}

bool Game::is_valid_next_move_not_considering_other_pawn(int row, int col,
                                                         int dr, int dc) const {
  if (dr == -1 && dc == 0) // up
    return row > 0 && openWaysUD[iud(row - 1, col)];
  if (dr == 1 && dc == 0) // down
    return row < 8 && openWaysUD[iud(row, col)];
  if (dr == 0 && dc == -1) // left
    return col > 0 && openWaysLR[i8(row, col - 1)];
  if (dr == 0 && dc == 1) // right
    return col < 8 && openWaysLR[i8(row, col)];
  return false;
}

bool Game::is_open_way(int row, int col, int dr, int dc) const {
  if (dr == -1 && dc == 0) // up
    return row > 0 && openWaysUD[(row - 1) * 9 + col];
  if (dr == 1 && dc == 0) // down
    return row < 8 && openWaysUD[row * 9 + col];
  if (dr == 0 && dc == -1) // left
    return col > 0 && openWaysLR[row * 8 + col - 1];
  if (dr == 0 && dc == 1) // right
    return col < 8 && openWaysLR[row * 8 + col];
  return false;
}

void Game::ensure_valid_next_positions() {
  if (validNextPositionsUpdated)
    return;
  validNextPositionsUpdated = true;
  std::memset(validNextPositions, 0, sizeof(validNextPositions));
  set_valid_next_positions_toward(kUp.dr, kUp.dc, kLeft.dr, kLeft.dc, kRight.dr,
                                  kRight.dc);
  set_valid_next_positions_toward(kDown.dr, kDown.dc, kLeft.dr, kLeft.dc,
                                  kRight.dr, kRight.dc);
  set_valid_next_positions_toward(kLeft.dr, kLeft.dc, kUp.dr, kUp.dc, kDown.dr,
                                  kDown.dc);
  set_valid_next_positions_toward(kRight.dr, kRight.dc, kUp.dr, kUp.dc,
                                  kDown.dr, kDown.dc);
}

bool Game::valid_next_position(int row, int col) {
  ensure_valid_next_positions();
  return validNextPositions[i9(row, col)] != 0;
}

void Game::set_valid_next_positions_toward(int dr, int dc, int sub1dr,
                                           int sub1dc, int sub2dr, int sub2dc) {
  const Pos cur = pawn_of_turn().position;
  if (!is_valid_next_move_not_considering_other_pawn(cur.row, cur.col, dr, dc))
    return;
  const Pos mainPos{cur.row + dr, cur.col + dc};
  const Pos other = pawn_of_not_turn().position;
  if (mainPos.row == other.row && mainPos.col == other.col) {
    if (is_valid_next_move_not_considering_other_pawn(mainPos.row, mainPos.col,
                                                      dr, dc)) {
      validNextPositions[i9(mainPos.row + dr, mainPos.col + dc)] = 1;
    } else {
      if (is_valid_next_move_not_considering_other_pawn(
              mainPos.row, mainPos.col, sub1dr, sub1dc)) {
        validNextPositions[i9(mainPos.row + sub1dr, mainPos.col + sub1dc)] = 1;
      }
      if (is_valid_next_move_not_considering_other_pawn(
              mainPos.row, mainPos.col, sub2dr, sub2dc)) {
        validNextPositions[i9(mainPos.row + sub2dr, mainPos.col + sub2dc)] = 1;
      }
    }
  } else {
    validNextPositions[i9(mainPos.row, mainPos.col)] = 1;
  }
}

bool Game::move_pawn(int row, int col, bool need_check) {
  if (need_check && !valid_next_position(row, col))
    return false;
  Pawn &p = pawn_of_turn();
  p.position.row = row;
  p.position.col = col;
  if (p.goalRow == p.position.row)
    winner = pawn_index_of_turn();
  set_turn(turn_ + 1);
  return true;
}

bool Game::test_if_adjacent_to_other_wall_for_horizontal_wall_left(
    int row, int col) const {
  if (col >= 1) {
    if (board.wallsV[i8(row, col - 1)])
      return true;
    if (row >= 1) {
      if (board.wallsV[i8(row - 1, col - 1)])
        return true;
    }
    if (row <= 6) {
      if (board.wallsV[i8(row + 1, col - 1)])
        return true;
    }
    if (col >= 2) {
      if (board.wallsH[i8(row, col - 2)])
        return true;
    }
  }
  return false;
}

bool Game::test_if_adjacent_to_other_wall_for_horizontal_wall_right(
    int row, int col) const {
  if (col <= 6) {
    if (board.wallsV[i8(row, col + 1)])
      return true;
    if (row >= 1) {
      if (board.wallsV[i8(row - 1, col + 1)])
        return true;
    }
    if (row <= 6) {
      if (board.wallsV[i8(row + 1, col + 1)])
        return true;
    }
    if (col <= 5) {
      if (board.wallsH[i8(row, col + 2)])
        return true;
    }
  }
  return false;
}

bool Game::test_if_adjacent_to_other_wall_for_horizontal_wall_middle(
    int row, int col) const {
  if (row >= 1) {
    if (board.wallsV[i8(row - 1, col)])
      return true;
  }
  if (row <= 6) {
    if (board.wallsV[i8(row + 1, col)])
      return true;
  }
  return false;
}

bool Game::test_if_connected_on_two_points_for_horizontal_wall(int row,
                                                               int col) const {
  const bool left =
      (col == 0) ||
      test_if_adjacent_to_other_wall_for_horizontal_wall_left(row, col);
  const bool right =
      (col == 7) ||
      test_if_adjacent_to_other_wall_for_horizontal_wall_right(row, col);
  const bool middle =
      test_if_adjacent_to_other_wall_for_horizontal_wall_middle(row, col);
  return (left && right) || (right && middle) || (middle && left);
}

bool Game::test_if_adjacent_to_other_wall_for_vertical_wall_top(int row,
                                                                int col) const {
  if (row >= 1) {
    if (board.wallsH[i8(row - 1, col)])
      return true;
    if (col >= 1) {
      if (board.wallsH[i8(row - 1, col - 1)])
        return true;
    }
    if (col <= 6) {
      if (board.wallsH[i8(row - 1, col + 1)])
        return true;
    }
    if (row >= 2) {
      if (board.wallsV[i8(row - 2, col)])
        return true;
    }
  }
  return false;
}

bool Game::test_if_adjacent_to_other_wall_for_vertical_wall_bottom(
    int row, int col) const {
  if (row <= 6) {
    if (board.wallsH[i8(row + 1, col)])
      return true;
    if (col >= 1) {
      if (board.wallsH[i8(row + 1, col - 1)])
        return true;
    }
    if (col <= 6) {
      if (board.wallsH[i8(row + 1, col + 1)])
        return true;
    }
    if (row <= 5) {
      if (board.wallsV[i8(row + 2, col)])
        return true;
    }
  }
  return false;
}

bool Game::test_if_adjacent_to_other_wall_for_vertical_wall_middle(
    int row, int col) const {
  if (col >= 1) {
    if (board.wallsH[i8(row, col - 1)])
      return true;
  }
  if (col <= 6) {
    if (board.wallsH[i8(row, col + 1)])
      return true;
  }
  return false;
}

bool Game::test_if_connected_on_two_points_for_vertical_wall(int row,
                                                             int col) const {
  const bool top =
      (row == 0) ||
      test_if_adjacent_to_other_wall_for_vertical_wall_top(row, col);
  const bool bottom =
      (row == 7) ||
      test_if_adjacent_to_other_wall_for_vertical_wall_bottom(row, col);
  const bool middle =
      test_if_adjacent_to_other_wall_for_vertical_wall_middle(row, col);
  return (top && bottom) || (bottom && middle) || (middle && top);
}

bool Game::dfs_path(int row, int col, int goalRow,
                    std::uint8_t *visited) const {
  static const Dir moves[4] = {kUp, kLeft, kRight, kDown};
  for (const Dir &m : moves) {
    if (is_open_way(row, col, m.dr, m.dc)) {
      const int nextRow = row + m.dr;
      const int nextCol = col + m.dc;
      if (!visited[i9(nextRow, nextCol)]) {
        visited[i9(nextRow, nextCol)] = 1;
        if (nextRow == goalRow)
          return true;
        if (dfs_path(nextRow, nextCol, goalRow, visited))
          return true;
      }
    }
  }
  return false;
}

bool Game::exist_path_to_goal_line_for(const Pawn &p) const {
  std::uint8_t visited[kN * kN] = {0};
  return dfs_path(p.position.row, p.position.col, p.goalRow, visited);
}

bool Game::exist_paths_to_goal_lines() const {
  return exist_path_to_goal_line_for(pawn_of_turn()) &&
         exist_path_to_goal_line_for(pawn_of_not_turn());
}

bool Game::test_if_exist_paths_after_horizontal_wall(int row, int col) {
  if (!test_if_connected_on_two_points_for_horizontal_wall(row, col))
    return true;
  openWaysUD[iud(row, col)] = 0;
  openWaysUD[iud(row, col + 1)] = 0;
  const bool result = exist_paths_to_goal_lines();
  openWaysUD[iud(row, col)] = 1;
  openWaysUD[iud(row, col + 1)] = 1;
  return result;
}

bool Game::test_if_exist_paths_after_vertical_wall(int row, int col) {
  if (!test_if_connected_on_two_points_for_vertical_wall(row, col))
    return true;
  openWaysLR[i8(row, col)] = 0;
  openWaysLR[i8(row + 1, col)] = 0;
  const bool result = exist_paths_to_goal_lines();
  openWaysLR[i8(row, col)] = 1;
  openWaysLR[i8(row + 1, col)] = 1;
  return result;
}

bool Game::is_possible_next_move(const Move &m) {
  if (m.type == MoveType::Pawn)
    return valid_next_position(m.row, m.col);
  if (m.type == MoveType::HorizontalWall)
    return test_if_exist_paths_after_horizontal_wall(m.row, m.col);
  if (m.type == MoveType::VerticalWall)
    return test_if_exist_paths_after_vertical_wall(m.row, m.col);
  return false;
}

void Game::adjust_probable_next_wall_after_horizontal_wall(int row, int col) {
  auto &probH = probableNextWallsH;
  auto &probV = probableNextWallsV;
  if (row >= 1) {
    probV[i8(row - 1, col)] = 1;
  }
  if (row <= 6) {
    probV[i8(row + 1, col)] = 1;
  }
  if (col >= 1) {
    probV[i8(row, col - 1)] = 1;
    if (row >= 1) {
      probV[i8(row - 1, col - 1)] = 1;
    }
    if (row <= 6) {
      probV[i8(row + 1, col - 1)] = 1;
    }
    if (col >= 2) {
      probH[i8(row, col - 2)] = 1;
      probV[i8(row, col - 2)] = 1;
      if (col >= 3) {
        probH[i8(row, col - 3)] = 1;
      }
    }
  }
  if (col <= 6) {
    probV[i8(row, col + 1)] = 1;
    if (row >= 1) {
      probV[i8(row - 1, col + 1)] = 1;
    }
    if (row <= 6) {
      probV[i8(row + 1, col + 1)] = 1;
    }
    if (col <= 5) {
      probH[i8(row, col + 2)] = 1;
      probV[i8(row, col + 2)] = 1;
      if (col <= 4) {
        probH[i8(row, col + 3)] = 1;
      }
    }
  }
}

void Game::adjust_probable_next_wall_after_vertical_wall(int row, int col) {
  auto &probH = probableNextWallsH;
  auto &probV = probableNextWallsV;
  if (col >= 1) {
    probH[i8(row, col - 1)] = 1;
  }
  if (col <= 6) {
    probH[i8(row, col + 1)] = 1;
  }
  if (row >= 1) {
    probH[i8(row - 1, col)] = 1;
    if (col >= 1) {
      probH[i8(row - 1, col - 1)] = 1;
    }
    if (col <= 6) {
      probH[i8(row - 1, col + 1)] = 1;
    }
    if (row >= 2) {
      probV[i8(row - 2, col)] = 1;
      probH[i8(row - 2, col)] = 1;
      if (row >= 3) {
        probV[i8(row - 3, col)] = 1;
      }
    }
  }
  if (row <= 6) {
    probH[i8(row + 1, col)] = 1;
    if (col >= 1) {
      probH[i8(row + 1, col - 1)] = 1;
    }
    if (col <= 6) {
      probH[i8(row + 1, col + 1)] = 1;
    }
    if (row <= 5) {
      probV[i8(row + 2, col)] = 1;
      probH[i8(row + 2, col)] = 1;
      if (row <= 4) {
        probV[i8(row + 3, col)] = 1;
      }
    }
  }
}

bool Game::place_horizontal_wall(int row, int col, bool need_check) {
  if (need_check && !test_if_exist_paths_after_horizontal_wall(row, col))
    return false;
  openWaysUD[iud(row, col)] = 0;
  openWaysUD[iud(row, col + 1)] = 0;
  validNextWallsV[i8(row, col)] = 0;
  validNextWallsH[i8(row, col)] = 0;
  if (col > 0)
    validNextWallsH[i8(row, col - 1)] = 0;
  if (col < 7)
    validNextWallsH[i8(row, col + 1)] = 0;
  board.wallsH[i8(row, col)] = 1;
  adjust_probable_next_wall_after_horizontal_wall(row, col);
  pawn_of_turn().numberOfLeftWalls--;
  set_turn(turn_ + 1);
  return true;
}

bool Game::place_vertical_wall(int row, int col, bool need_check) {
  if (need_check && !test_if_exist_paths_after_vertical_wall(row, col))
    return false;
  openWaysLR[i8(row, col)] = 0;
  openWaysLR[i8(row + 1, col)] = 0;
  validNextWallsH[i8(row, col)] = 0;
  validNextWallsV[i8(row, col)] = 0;
  if (row > 0)
    validNextWallsV[i8(row - 1, col)] = 0;
  if (row < 7)
    validNextWallsV[i8(row + 1, col)] = 0;
  board.wallsV[i8(row, col)] = 1;
  adjust_probable_next_wall_after_vertical_wall(row, col);
  pawn_of_turn().numberOfLeftWalls--;
  set_turn(turn_ + 1);
  return true;
}

bool Game::do_move(const Move &m, bool need_check) {
  if (m.type == MoveType::Pawn)
    return move_pawn(m.row, m.col, need_check);
  if (m.type == MoveType::HorizontalWall)
    return place_horizontal_wall(m.row, m.col, need_check);
  if (m.type == MoveType::VerticalWall)
    return place_vertical_wall(m.row, m.col, need_check);
  return false;
}

void Game::set_walls_beside_pawn(std::uint8_t *h, std::uint8_t *v,
                                 const Pawn &pawn) {
  const int row = pawn.position.row;
  const int col = pawn.position.col;
  if (row >= 1) {
    if (col >= 1) {
      h[i8(row - 1, col - 1)] = 1;
      v[i8(row - 1, col - 1)] = 1;
      if (col >= 2) {
        h[i8(row - 1, col - 2)] = 1;
      }
    }
    if (col <= 7) {
      h[i8(row - 1, col)] = 1;
      v[i8(row - 1, col)] = 1;
      if (col <= 6) {
        h[i8(row - 1, col + 1)] = 1;
      }
    }
    if (row >= 2) {
      if (col >= 1) {
        v[i8(row - 2, col - 1)] = 1;
      }
      if (col <= 7) {
        v[i8(row - 2, col)] = 1;
      }
    }
  }
  if (row <= 7) {
    if (col >= 1) {
      h[i8(row, col - 1)] = 1;
      v[i8(row, col - 1)] = 1;
      if (col >= 2) {
        h[i8(row, col - 2)] = 1;
      }
    }
    if (col <= 7) {
      h[i8(row, col)] = 1;
      v[i8(row, col)] = 1;
      if (col <= 6) {
        h[i8(row, col + 1)] = 1;
      }
    }
    if (row <= 6) {
      if (col >= 1) {
        v[i8(row + 1, col - 1)] = 1;
      }
      if (col <= 7) {
        v[i8(row + 1, col)] = 1;
      }
    }
  }
}

void Game::ensure_probable_valid_next_walls() {
  if (probableValidNextWallsUpdated)
    return;
  probableValidNextWallsUpdated = true;

  std::memcpy(probableValidNextWallsH, probableNextWallsH,
              sizeof(probableValidNextWallsH));
  std::memcpy(probableValidNextWallsV, probableNextWallsV,
              sizeof(probableValidNextWallsV));

  // leftmost and rightmost horizontal walls after several turns
  if (turn_ >= 6) {
    for (int i = 0; i < 8; ++i) {
      probableValidNextWallsH[i8(i, 0)] = 1;
      probableValidNextWallsH[i8(i, 7)] = 1;
    }
  }

  // near pawns: disturb opponent
  if (turn_ >= 3) {
    set_walls_beside_pawn(probableValidNextWallsH, probableValidNextWallsV,
                          pawn_of_not_turn());
  }
  // near pawns: support myself
  bool anyWall = false;
  for (int i = 0; i < kW * kW; ++i) {
    if (board.wallsH[i] || board.wallsV[i]) {
      anyWall = true;
      break;
    }
  }
  if (turn_ >= 6 || anyWall) {
    set_walls_beside_pawn(probableValidNextWallsH, probableValidNextWallsV,
                          pawn_of_turn());
  }

  for (int i = 0; i < kW * kW; ++i) {
    probableValidNextWallsH[i] &= validNextWallsH[i];
    probableValidNextWallsV[i] &= validNextWallsV[i];
  }
}

// ---------------------------------------------------------------- AI helpers
// （对应 ai.js 里的 static 方法与工具函数）

namespace {

struct Precomp {
  bool updated = false;
  std::uint8_t prev[kN * kN]; // 前驱格下标，0xFF 表示无，0xFE 见 kPrevAlias
  std::uint8_t next[kN * kN]; // 后继格下标，0xFF 表示无
  double distanceToGoal = 0.0;
};

// 原 JS 的 BFS 把 pawn.position 对象本身放进队列，prev 里指向起点的项因此
// 与该对象共享引用；棋子移动后这些 prev 读到的是棋子的新位置。
// 为保持逐手行为一致，这里用 kPrevAlias 标记“指向起点”的前驱，
// 读取时替换成棋子当时的位置。
constexpr std::uint8_t kPrevAlias = 0xFE;

template <typename T> void shuffle_array(T *arr, int n, Rng &rng) {
  for (int i = n - 1; i > 0; --i) {
    const int j = static_cast<int>(std::floor(rng.next_double() * (i + 1)));
    std::swap(arr[i], arr[j]);
  }
}

std::vector<int> indices_of_min(const double *arr, int n) {
  double minV = kInf;
  std::vector<int> indices;
  for (int i = 0; i < n; ++i) {
    if (arr[i] < minV) {
      minV = arr[i];
      indices.clear();
      indices.push_back(i);
    } else if (arr[i] == minV) {
      indices.push_back(i);
    }
  }
  return indices;
}

std::vector<int> indices_of_max(const double *arr, int n) {
  double maxV = -kInf;
  std::vector<int> indices;
  for (int i = 0; i < n; ++i) {
    if (arr[i] > maxV) {
      maxV = arr[i];
      indices.clear();
      indices.push_back(i);
    } else if (arr[i] == maxV) {
      indices.push_back(i);
    }
  }
  return indices;
}

// AI.getRandomShortestPathToGoal：带随机方向顺序的 BFS。
void get_random_shortest_path_to_goal(const Pawn &pawn, const Game &game,
                                      Rng &rng, double *dist,
                                      std::uint8_t *prev, Pos &goalPos,
                                      bool &hasGoal) {
  bool visited[kN * kN] = {false};
  for (int i = 0; i < kN * kN; ++i) {
    dist[i] = kInf;
    prev[i] = 0xFF;
  }
  Dir moves[4] = {kUp, kRight, kDown, kLeft};
  shuffle_array(moves, 4, rng);

  int queue[kN * kN];
  int head = 0;
  int tail = 0;
  const int start = i9(pawn.position.row, pawn.position.col);
  visited[start] = true;
  dist[start] = 0.0;
  queue[tail++] = start;

  hasGoal = false;
  while (head < tail) {
    const int ci = queue[head++];
    const Pos position{ci / 9, ci % 9};
    if (position.row == pawn.goalRow) {
      goalPos = position;
      hasGoal = true;
      return;
    }
    for (const Dir &m : moves) {
      if (game.is_open_way(position.row, position.col, m.dr, m.dc)) {
        const Pos nextPosition{position.row + m.dr, position.col + m.dc};
        const int ni = i9(nextPosition.row, nextPosition.col);
        if (!visited[ni]) {
          dist[ni] = dist[ci] + 1.0;
          prev[ni] = (ci == start) ? kPrevAlias : static_cast<std::uint8_t>(ci);
          visited[ni] = true;
          queue[tail++] = ni;
        }
      }
    }
  }
}

void get_next_by_reversing_prev(const std::uint8_t *prev, const Pos &goalPos,
                                std::uint8_t *next, int startIdx) {
  std::memset(next, 0xFF, kN * kN);
  int position = i9(goalPos.row, goalPos.col);
  while (prev[position] != 0xFF) {
    const std::uint8_t p = prev[position];
    const int prevPosition = (p == kPrevAlias) ? startIdx : static_cast<int>(p);
    next[prevPosition] = static_cast<std::uint8_t>(position);
    position = prevPosition;
  }
}

// AI.get2DArrayPrevAndNextAndDistanceToGoalFor
void get_2d_prev_next_and_distance(const Pawn &pawn, const Game &game, Rng &rng,
                                   Precomp &out) {
  double dist[kN * kN];
  std::uint8_t prev[kN * kN];
  Pos goalPos;
  bool hasGoal = false;
  get_random_shortest_path_to_goal(pawn, game, rng, dist, prev, goalPos,
                                   hasGoal);
  if (!hasGoal) {
    out.distanceToGoal = kInf;
    std::memset(out.prev, 0xFF, sizeof(out.prev));
    std::memset(out.next, 0xFF, sizeof(out.next));
  } else {
    out.distanceToGoal = dist[i9(goalPos.row, goalPos.col)];
    std::memcpy(out.prev, prev, sizeof(out.prev));
    get_next_by_reversing_prev(prev, goalPos, out.next,
                               i9(pawn.position.row, pawn.position.col));
  }
  out.updated = true;
}

// AI.getShortestDistanceToGoalFor
double get_shortest_distance_to_goal_for(const Pawn &pawn, const Game &game,
                                         Rng &rng) {
  double dist[kN * kN];
  std::uint8_t prev[kN * kN];
  Pos goalPos;
  bool hasGoal = false;
  get_random_shortest_path_to_goal(pawn, game, rng, dist, prev, goalPos,
                                   hasGoal);
  if (!hasGoal)
    return kInf;
  return dist[i9(goalPos.row, goalPos.col)];
}

// AI.getArrOfValidNextPositionTuples：validNextPositions == true
// 的格子（行优先）
std::vector<Pos> valid_next_position_tuples(Game &game) {
  game.ensure_valid_next_positions();
  std::vector<Pos> out;
  for (int r = 0; r < kN; ++r)
    for (int c = 0; c < kN; ++c)
      if (game.validNextPositions[i9(r, c)])
        out.push_back({r, c});
  return out;
}

// AI.chooseShortestPathNextPawnPositionsThoroughly
std::vector<Pos> choose_shortest_path_next_pawn_positions_thoroughly(Game &game,
                                                                     Rng &rng) {
  const std::vector<Pos> valids = valid_next_position_tuples(game);
  std::vector<double> distances;
  distances.reserve(valids.size());
  for (const Pos &v : valids) {
    Game cloned = Game::clone(game);
    cloned.move_pawn(v.row, v.col);
    const double distance = get_shortest_distance_to_goal_for(
        cloned.pawn_of_not_turn(), cloned, rng);
    distances.push_back(distance);
  }
  std::vector<Pos> nextPositions;
  const std::vector<int> mins =
      indices_of_min(distances.data(), static_cast<int>(distances.size()));
  for (int index : mins)
    nextPositions.push_back(valids[static_cast<std::size_t>(index)]);
  return nextPositions;
}

// AI.chooseLongestPathNextPawnPositionsThoroughly
std::vector<Pos> choose_longest_path_next_pawn_positions_thoroughly(Game &game,
                                                                    Rng &rng) {
  const std::vector<Pos> valids = valid_next_position_tuples(game);
  std::vector<double> distances;
  distances.reserve(valids.size());
  for (const Pos &v : valids) {
    Game cloned = Game::clone(game);
    cloned.move_pawn(v.row, v.col);
    const double distance = get_shortest_distance_to_goal_for(
        cloned.pawn_of_not_turn(), cloned, rng);
    distances.push_back(distance);
  }
  std::vector<Pos> nextPositions;
  const std::vector<int> maxs =
      indices_of_max(distances.data(), static_cast<int>(distances.size()));
  for (int index : maxs)
    nextPositions.push_back(valids[static_cast<std::size_t>(index)]);
  return nextPositions;
}

bool are_pawns_adjacent(const Game &game) {
  const Pos &a = game.pawn_of_not_turn().position;
  const Pos &b = game.pawn_of_turn().position;
  return (a.row == b.row && std::abs(a.col - b.col) == 1) ||
         (a.col == b.col && std::abs(a.row - b.row) == 1);
}

// AI.chooseShortestPathNextPawnPosition
bool choose_shortest_path_next_pawn_position(Game &game, Rng &rng, Pos &out) {
  if (are_pawns_adjacent(game)) {
    const std::vector<Pos> nextPositions =
        choose_shortest_path_next_pawn_positions_thoroughly(game, rng);
    if (nextPositions.empty())
      return false;
    out = nextPositions[static_cast<std::size_t>(
        rng.random_index(static_cast<int>(nextPositions.size())))];
    return true;
  }
  Precomp c;
  get_2d_prev_next_and_distance(game.pawn_of_turn(), game, rng, c);
  const Pos cur = game.pawn_of_turn().position;
  const std::uint8_t np = c.next[i9(cur.row, cur.col)];
  if (np == 0xFF)
    return false;
  out = {np / 9, np % 9};
  return true;
}

// Game.getArrOfProbableValidNoBlockNextHorizontalWallPositions
std::vector<Pos> probable_valid_no_block_next_horizontal_walls(Game &game) {
  game.ensure_probable_valid_next_walls();
  std::vector<Pos> out;
  for (int r = 0; r < kW; ++r)
    for (int c = 0; c < kW; ++c)
      if (game.probableValidNextWallsH[i8(r, c)] &&
          game.test_if_exist_paths_after_horizontal_wall(r, c))
        out.push_back({r, c});
  return out;
}

// Game.getArrOfProbableValidNoBlockNextVerticalWallPositions
std::vector<Pos> probable_valid_no_block_next_vertical_walls(Game &game) {
  game.ensure_probable_valid_next_walls();
  std::vector<Pos> out;
  for (int r = 0; r < kW; ++r)
    for (int c = 0; c < kW; ++c)
      if (game.probableValidNextWallsV[i8(r, c)] &&
          game.test_if_exist_paths_after_vertical_wall(r, c))
        out.push_back({r, c});
  return out;
}

// AI.getAllShortestPathsToEveryPosition（多前驱 BFS）
struct AllShortestPaths {
  double dist[kN * kN];
  std::uint8_t prevCount[kN * kN];
  std::uint8_t prevList[kN * kN][4];
};

void get_all_shortest_paths_to_every_position(const Pawn &pawn,
                                              const Game &game,
                                              AllShortestPaths &out) {
  bool searched[kN * kN] = {false};
  bool visited[kN * kN] = {false};
  for (int i = 0; i < kN * kN; ++i) {
    out.dist[i] = kInf;
    out.prevCount[i] = 0;
  }
  const Dir moves[4] = {kUp, kRight, kDown, kLeft};
  int queue[kN * kN];
  int head = 0;
  int tail = 0;
  const int start = i9(pawn.position.row, pawn.position.col);
  visited[start] = true;
  out.dist[start] = 0.0;
  queue[tail++] = start;

  while (head < tail) {
    const int ci = queue[head++];
    const Pos position{ci / 9, ci % 9};
    for (const Dir &m : moves) {
      if (!game.is_open_way(position.row, position.col, m.dr, m.dc))
        continue;
      const Pos nextPosition{position.row + m.dr, position.col + m.dc};
      const int ni = i9(nextPosition.row, nextPosition.col);
      if (searched[ni])
        continue;
      const double alt = out.dist[ci] + 1.0;
      if (alt < out.dist[ni]) {
        out.dist[ni] = alt;
        out.prevCount[ni] = 1;
        out.prevList[ni][0] = static_cast<std::uint8_t>(ci);
      } else if (alt == out.dist[ni]) {
        out.prevList[ni][out.prevCount[ni]++] = static_cast<std::uint8_t>(ci);
      }
      if (!visited[ni]) {
        visited[ni] = true;
        queue[tail++] = ni;
      }
    }
    searched[ci] = true;
  }
}

// AI.getValidNextWallsDisturbPathOf
void get_valid_next_walls_disturb_path_of(const Pawn &pawn, Game &game,
                                          std::uint8_t *outH,
                                          std::uint8_t *outV) {
  std::uint8_t validH[kW * kW] = {0};
  std::uint8_t validV[kW * kW] = {0};

  bool visited[kN * kN] = {false};
  AllShortestPaths ap;
  get_all_shortest_paths_to_every_position(pawn, game, ap);
  const int goalRow = pawn.goalRow;

  // goalCols = indicesOfMin(dist[goalRow])
  double rowVals[kN];
  for (int c = 0; c < kN; ++c)
    rowVals[c] = ap.dist[i9(goalRow, c)];
  const std::vector<int> goalCols = indices_of_min(rowVals, kN);

  int queue[kN * kN + kN];
  int head = 0;
  int tail = 0;
  for (int c : goalCols)
    queue[tail++] = i9(goalRow, c);

  while (head < tail) {
    const int ci = queue[head++];
    const Pos position{ci / 9, ci % 9};
    const int prevs = ap.prevCount[ci];
    if (prevs == 0) {
      // 起点没有前驱；JS 版此时若队列非空会抛错，正常局面不会出现。
      continue;
    }
    for (int k = 0; k < prevs; ++k) {
      const int pi = ap.prevList[ci][k];
      const Pos prevPosition{pi / 9, pi % 9};
      const int dr = position.row - prevPosition.row;
      const int dc = position.col - prevPosition.col;
      if (dr == -1 && dc == 0) { // up
        if (prevPosition.col < 8)
          validH[i8(prevPosition.row - 1, prevPosition.col)] = 1;
        if (prevPosition.col > 0)
          validH[i8(prevPosition.row - 1, prevPosition.col - 1)] = 1;
      } else if (dr == 1 && dc == 0) { // down
        if (prevPosition.col < 8)
          validH[i8(prevPosition.row, prevPosition.col)] = 1;
        if (prevPosition.col > 0)
          validH[i8(prevPosition.row, prevPosition.col - 1)] = 1;
      } else if (dr == 0 && dc == -1) { // left
        if (prevPosition.row < 8)
          validV[i8(prevPosition.row, prevPosition.col - 1)] = 1;
        if (prevPosition.row > 0)
          validV[i8(prevPosition.row - 1, prevPosition.col - 1)] = 1;
      } else if (dr == 0 && dc == 1) { // right
        if (prevPosition.row < 8)
          validV[i8(prevPosition.row, prevPosition.col)] = 1;
        if (prevPosition.row > 0)
          validV[i8(prevPosition.row - 1, prevPosition.col)] = 1;
      }
      if (!visited[pi]) {
        visited[pi] = true;
        queue[tail++] = pi;
      }
    }
  }

  // add (2) walls beside the pawn
  Game::set_walls_beside_pawn(validH, validV, pawn);
  for (int i = 0; i < kW * kW; ++i) {
    outH[i] = static_cast<std::uint8_t>(validH[i] & game.validNextWallsH[i]);
    outV[i] = static_cast<std::uint8_t>(validV[i] & game.validNextWallsV[i]);
  }
}

struct WallLists {
  std::vector<Pos> h;
  std::vector<Pos> v;
};

// Game.getArrOfValidNoBlockNextWallsDisturbPathOf
WallLists valid_no_block_next_walls_disturb_path_of(Game &game,
                                                    const Pawn &pawn) {
  std::uint8_t rawH[kW * kW];
  std::uint8_t rawV[kW * kW];
  get_valid_next_walls_disturb_path_of(pawn, game, rawH, rawV);
  WallLists out;
  for (int r = 0; r < kW; ++r)
    for (int c = 0; c < kW; ++c)
      if (rawH[i8(r, c)] &&
          game.test_if_exist_paths_after_horizontal_wall(r, c))
        out.h.push_back({r, c});
  for (int r = 0; r < kW; ++r)
    for (int c = 0; c < kW; ++c)
      if (rawV[i8(r, c)] && game.test_if_exist_paths_after_vertical_wall(r, c))
        out.v.push_back({r, c});
  return out;
}

// 定向放墙（替换原 AI.chooseProbableNextWall 的均匀随机）：
// 把双方当前最短路经过的边映射成「会挡住这条边的墙」位图，按
// 「挡住对手最短路 +2、挡住自己最短路 -3」给候选墙打分，只在最高分里随机挑，
// 并跳过会封死任一方路径的非法墙。返回 none 表示没有值得放的墙。
Move choose_targeted_next_wall(Game &game, const Precomp caches[2],
                               int turnPawnIndex, Rng &rng) {
  game.ensure_probable_valid_next_walls();

  std::uint64_t oppH = 0, oppV = 0, selfH = 0, selfV = 0;
  auto mark_path = [&](int pawnIndex, std::uint64_t &mh, std::uint64_t &mv) {
    const Precomp &c = caches[pawnIndex];
    const Pos &p = game.board.pawns[pawnIndex].position;
    int cur = i9(p.row, p.col);
    std::uint8_t nxt = c.next[cur];
    int guard = 0;
    while (nxt != 0xFF && guard++ < kN * kN) {
      const int r = cur / 9, col = cur % 9;
      const int nr = nxt / 9, nc = nxt % 9;
      if (nr == r - 1) { // 上：H(r-1, col-1) / H(r-1, col)
        if (r >= 1 && col >= 1)
          mh |= 1ull << i8(r - 1, col - 1);
        if (r >= 1 && col <= 7)
          mh |= 1ull << i8(r - 1, col);
      } else if (nr == r + 1) { // 下：H(r, col-1) / H(r, col)
        if (r <= 7 && col >= 1)
          mh |= 1ull << i8(r, col - 1);
        if (r <= 7 && col <= 7)
          mh |= 1ull << i8(r, col);
      } else if (nc == col - 1) { // 左：V(r-1, col-1) / V(r, col-1)
        if (col >= 1 && r >= 1)
          mv |= 1ull << i8(r - 1, col - 1);
        if (col >= 1 && r <= 7)
          mv |= 1ull << i8(r, col - 1);
      } else if (nc == col + 1) { // 右：V(r-1, col) / V(r, col)
        if (col <= 7 && r >= 1)
          mv |= 1ull << i8(r - 1, col);
        if (col <= 7 && r <= 7)
          mv |= 1ull << i8(r, col);
      }
      cur = nxt;
      nxt = c.next[cur];
    }
  };
  mark_path(1 - turnPawnIndex, oppH, oppV);
  mark_path(turnPawnIndex, selfH, selfV);

  Move best[kW * kW * 2];
  int count = 0;
  int bestScore = -1000000;
  auto consider = [&](const Move &m, int bit, std::uint64_t om,
                      std::uint64_t sm) {
    const int oppHit = static_cast<int>((om >> bit) & 1ull);
    const int selfHit = static_cast<int>((sm >> bit) & 1ull);
    const int score = 2 * oppHit - 3 * selfHit;
    if (score > bestScore) {
      bestScore = score;
      count = 0;
      best[count++] = m;
    } else if (score == bestScore && count < kW * kW * 2) {
      best[count++] = m;
    }
  };
  for (int r = 0; r < kW; ++r) {
    for (int c = 0; c < kW; ++c) {
      const int b = i8(r, c);
      if (game.probableValidNextWallsH[b])
        consider(Move::horizontal_wall(r, c), b, oppH, selfH);
      if (game.probableValidNextWallsV[b])
        consider(Move::vertical_wall(r, c), b, oppV, selfV);
    }
  }
  if (count == 0 || bestScore < 0)
    return Move::none();
  int idx = rng.random_index(count);
  while (!game.is_possible_next_move(best[idx])) {
    for (int k = idx; k + 1 < count; ++k)
      best[k] = best[k + 1];
    --count;
    if (count == 0)
      return Move::none();
    idx = rng.random_index(count);
  }
  return best[idx];
}

// ---------------------------------------------------------------- MCTS

struct MNode {
  Move move;
  MNode *parent = nullptr;
  double uctConst = 0.2;
  int numWins = 0;
  int numSims = 0;
  bool isTerminal = false;
  std::vector<MNode *> children;

  bool is_leaf() const { return children.empty(); }
  bool is_new() const { return numSims == 0; }
};

double node_uct(const MNode *n) {
  if (n->parent == nullptr || n->parent->numSims == 0)
    return kInf; // JS 版此处会抛 UCT_ERROR；正常搜索路径不会走到
  if (n->numSims == 0)
    return kInf;
  return static_cast<double>(n->numWins) / n->numSims +
         std::sqrt(
             (n->uctConst * std::log(static_cast<double>(n->parent->numSims))) /
             n->numSims);
}

class MonteCarloTreeSearch {
public:
  MonteCarloTreeSearch(const Game &game, double uctConst, Rng *rng)
      : game_(Game::clone(game)), uctConst_(uctConst), rng_(rng) {
    root_ = make_node(Move::none(), nullptr);
  }

  int total_num_of_simulations() const { return totalNumOfSimulations_; }
  MNode *root() const { return root_; }

  // 跨步树复用：把「我方上一步 myLastMove → 对手应手」对应的孙节点提升为新根。
  // 新局面与树中实际走法不一致（新开一局、悔棋等）时返回 false，由调用方重建。
  bool advance_root(const Move &myLastMove, const Game &newGame) {
    if (root_ == nullptr || myLastMove.is_none())
      return false;
    MNode *chosen = nullptr;
    for (MNode *c : root_->children) {
      if (c->move == myLastMove) {
        chosen = c;
        break;
      }
    }
    if (chosen == nullptr)
      return false;
    Game afterMine = game_;
    afterMine.do_move(myLastMove);
    if (afterMine.winner != -1)
      return false;
    MNode *nextRoot = nullptr;
    for (MNode *d : chosen->children) {
      Game g2 = afterMine;
      g2.do_move(d->move);
      if (g2.same_position(newGame)) {
        nextRoot = d;
        break;
      }
    }
    if (nextRoot == nullptr)
      return false;
    std::deque<MNode> fresh;
    root_ = copy_subtree(nextRoot, nullptr, fresh);
    arena_ = std::move(fresh);
    game_ = Game::clone(newGame);
    totalNumOfSimulations_ = 0;
    return true;
  }

  void search(int numOfSimulations) {
    MNode *currentNode = root_;
    const int limit = totalNumOfSimulations_ + numOfSimulations;
    while (totalNumOfSimulations_ < limit) {
      // Selection
      if (currentNode->isTerminal) {
        rollout(currentNode);
        currentNode = root_;
      } else if (currentNode->is_leaf()) {
        if (currentNode->is_new()) {
          rollout(currentNode);
          currentNode = root_;
        } else {
          // Expansion
          Game simulationGame = get_simulation_game_at_node(currentNode);
          if (simulationGame.pawn_of_not_turn().numberOfLeftWalls > 0) {
            const std::vector<Pos> nextPositionTuples =
                valid_next_position_tuples(simulationGame);
            for (const Pos &p : nextPositionTuples)
              add_child(currentNode, Move::pawn(p.row, p.col));
            if (simulationGame.pawn_of_turn().numberOfLeftWalls > 0) {
              const std::vector<Pos> hs =
                  probable_valid_no_block_next_horizontal_walls(simulationGame);
              for (const Pos &p : hs)
                add_child(currentNode, Move::horizontal_wall(p.row, p.col));
              const std::vector<Pos> vs =
                  probable_valid_no_block_next_vertical_walls(simulationGame);
              for (const Pos &p : vs)
                add_child(currentNode, Move::vertical_wall(p.row, p.col));
            }
          } else {
            // 对手没墙了：只走最短路 + 只在能干扰对手路径处放墙
            const std::vector<Pos> nextPositions =
                choose_shortest_path_next_pawn_positions_thoroughly(
                    simulationGame, *rng_);
            for (const Pos &p : nextPositions)
              add_child(currentNode, Move::pawn(p.row, p.col));
            if (simulationGame.pawn_of_turn().numberOfLeftWalls > 0) {
              const WallLists walls = valid_no_block_next_walls_disturb_path_of(
                  simulationGame, simulationGame.pawn_of_not_turn());
              for (const Pos &p : walls.h)
                add_child(currentNode, Move::horizontal_wall(p.row, p.col));
              for (const Pos &p : walls.v)
                add_child(currentNode, Move::vertical_wall(p.row, p.col));
            }
          }
          if (currentNode->children.empty()) {
            // JS 版 randomChoice([]) 会异常；正常局面不会出现，这里兜底
            currentNode->isTerminal = true;
            rollout(currentNode);
            currentNode = root_;
          } else {
            MNode *child =
                currentNode
                    ->children[static_cast<std::size_t>(rng_->random_index(
                        static_cast<int>(currentNode->children.size())))];
            rollout(child);
            currentNode = root_;
          }
        }
      } else {
        currentNode = max_uct_child(currentNode);
      }
    }
  }

  // root.maxSimsChild
  MNode *max_sims_child(MNode *node) const {
    MNode *best = nullptr;
    int maxSims = -1;
    for (MNode *c : node->children) {
      if (c->numSims > maxSims) {
        maxSims = c->numSims;
        best = c;
      }
    }
    return best;
  }

private:
  MNode *make_node(const Move &move, MNode *parent) {
    arena_.emplace_back();
    MNode *n = &arena_.back();
    n->move = move;
    n->parent = parent;
    n->uctConst = uctConst_;
    return n;
  }

  // 把 src 为根的子树复制进 dst（保留访问数 / 胜场），返回新根。
  static MNode *copy_subtree(MNode *src, MNode *parent,
                             std::deque<MNode> &dst) {
    dst.emplace_back();
    MNode *n = &dst.back();
    n->move = src->move;
    n->parent = parent;
    n->uctConst = src->uctConst;
    n->numWins = src->numWins;
    n->numSims = src->numSims;
    n->isTerminal = src->isTerminal;
    n->children.reserve(src->children.size());
    for (MNode *c : src->children)
      n->children.push_back(copy_subtree(c, n, dst));
    return n;
  }

  void add_child(MNode *parent, const Move &move) {
    parent->children.push_back(make_node(move, parent));
  }

  MNode *max_uct_child(MNode *node) {
    double maxUCT = -kInf;
    std::vector<int> indices;
    for (int i = 0; i < static_cast<int>(node->children.size()); ++i) {
      const double uct = node_uct(node->children[static_cast<std::size_t>(i)]);
      if (uct > maxUCT) {
        maxUCT = uct;
        indices.clear();
        indices.push_back(i);
      } else if (uct == maxUCT) {
        indices.push_back(i);
      }
    }
    const int pick = indices[static_cast<std::size_t>(
        rng_->random_index(static_cast<int>(indices.size())))];
    return node->children[static_cast<std::size_t>(pick)];
  }

  // MCTS.getSimulationGameAtNode：克隆根局面并从根重放路径上的着法
  Game get_simulation_game_at_node(MNode *node) {
    Game simulationGame = Game::clone(game_);
    replayStack_.clear();
    for (MNode *ancestor = node; ancestor->parent != nullptr;
         ancestor = ancestor->parent)
      replayStack_.push_back(ancestor->move);
    while (!replayStack_.empty()) {
      simulationGame.do_move(replayStack_.back());
      replayStack_.pop_back();
    }
    return simulationGame;
  }

  // MCTS.rollout（playout）
  void rollout(MNode *node) {
    totalNumOfSimulations_++;
    Game simulationGame = get_simulation_game_at_node(node);

    const int nodePawnIndex = simulationGame.pawn_index_of_not_turn();
    if (simulationGame.winner != -1)
      node->isTerminal = true;

    Precomp cacheForPawns[2];
    bool pawnMoveFlag = false;

    while (simulationGame.winner == -1) {
      if (!cacheForPawns[0].updated) {
        get_2d_prev_next_and_distance(simulationGame.board.pawns[0],
                                      simulationGame, *rng_, cacheForPawns[0]);
      }
      if (!cacheForPawns[1].updated) {
        get_2d_prev_next_and_distance(simulationGame.board.pawns[1],
                                      simulationGame, *rng_, cacheForPawns[1]);
      }

      const int pawnIndexOfTurn = simulationGame.pawn_index_of_turn();
      const Pawn &pawnOfTurn = simulationGame.pawn_of_turn();

      // 放墙概率随双方到目标的最短距离差自适应：领先就快走，落后就多堵。
      double wallProb = 0.3;
      const double dSelf = cacheForPawns[pawnIndexOfTurn].distanceToGoal;
      const double dOpp = cacheForPawns[1 - pawnIndexOfTurn].distanceToGoal;
      if (std::isfinite(dSelf) && std::isfinite(dOpp)) {
        wallProb = 0.3 - 0.1 * (dOpp - dSelf);
        if (wallProb < 0.1)
          wallProb = 0.1;
        if (wallProb > 0.5)
          wallProb = 0.5;
      }

      if (rng_->next_double() >= wallProb) {
        // 按最短路走一步
        pawnMoveFlag = false;
        Precomp &cache = cacheForPawns[pawnIndexOfTurn];
        const Pos currentPosition = pawnOfTurn.position;
        const std::uint8_t np =
            cache.next[i9(currentPosition.row, currentPosition.col)];
        if (np == 0xFF) {
          // JS 版会抛 "already in goal Position...."；正常不会走到
          break;
        }
        Pos nextPosition{np / 9, np % 9};
        if (are_pawns_adjacent(simulationGame)) {
          const std::uint8_t nnp =
              cache.next[i9(nextPosition.row, nextPosition.col)];
          if (nnp != 0xFF &&
              simulationGame.valid_next_position(nnp / 9, nnp % 9)) {
            nextPosition = {nnp / 9, nnp % 9};
            cache.distanceToGoal -= 2;
          } else {
            const std::vector<Pos> nextPositions =
                choose_shortest_path_next_pawn_positions_thoroughly(
                    simulationGame, *rng_);
            if (nextPositions.empty())
              break;
            const Pos chosen = nextPositions[static_cast<std::size_t>(
                rng_->random_index(static_cast<int>(nextPositions.size())))];
            if (chosen.row == nextPosition.row &&
                chosen.col == nextPosition.col) {
              cache.distanceToGoal -= 1;
            } else {
              nextPosition = chosen;
              cache.updated = false;
            }
          }
        } else {
          cache.distanceToGoal -= 1;
        }
        simulationGame.move_pawn(nextPosition.row, nextPosition.col);
      } else if (!pawnMoveFlag && pawnOfTurn.numberOfLeftWalls > 0) {
        // 放一面定向候选墙（挡住对手最短路、尽量不挡自己）
        const Move nextMove = choose_targeted_next_wall(
            simulationGame, cacheForPawns, pawnIndexOfTurn, *rng_);
        if (!nextMove.is_none()) {
          simulationGame.do_move(nextMove);
          cacheForPawns[0].updated = false;
          cacheForPawns[1].updated = false;
        } else {
          pawnMoveFlag = true;
        }
      } else {
        // 退一步
        pawnMoveFlag = false;
        Precomp &cache = cacheForPawns[pawnIndexOfTurn];
        const Pos currentPosition = pawnOfTurn.position;
        std::uint8_t pp =
            cache.prev[i9(currentPosition.row, currentPosition.col)];
        if (pp == kPrevAlias) // 与 JS 的引用共享一致：解析为棋子当前位置
          pp = static_cast<std::uint8_t>(
              i9(currentPosition.row, currentPosition.col));
        Pos prevPosition;
        if (pp == 0xFF || !simulationGame.valid_next_position(pp / 9, pp % 9)) {
          const std::vector<Pos> prevPositions =
              choose_longest_path_next_pawn_positions_thoroughly(simulationGame,
                                                                 *rng_);
          if (prevPositions.empty())
            break;
          prevPosition = prevPositions[static_cast<std::size_t>(
              rng_->random_index(static_cast<int>(prevPositions.size())))];
          cache.updated = false;
        } else {
          prevPosition = {pp / 9, pp % 9};
          cache.distanceToGoal += 1;
        }
        simulationGame.move_pawn(prevPosition.row, prevPosition.col);
      }
    }

    // Backpropagation
    MNode *ancestor = node;
    int ancestorPawnIndex = nodePawnIndex;
    while (ancestor != nullptr) {
      ancestor->numSims++;
      if (simulationGame.winner == ancestorPawnIndex)
        ancestor->numWins++;
      ancestor = ancestor->parent;
      ancestorPawnIndex = (ancestorPawnIndex + 1) % 2;
    }
  }

  Game game_;
  double uctConst_;
  Rng *rng_;
  MNode *root_ = nullptr;
  int totalNumOfSimulations_ = 0;
  std::deque<MNode> arena_;
  std::vector<Move> replayStack_;
};

} // namespace

// ---------------------------------------------------------------- AI

struct AI::Impl {
  struct Worker {
    std::unique_ptr<MonteCarloTreeSearch> tree;
    Rng rng;
  };

  int rollouts = 1;
  double uctConst = 0.2;
  int threads = 1;
  std::vector<std::unique_ptr<Worker>> workers;
  Move lastChosen = Move::none();
  double lastWinRate = 0.0;
  long lastElapsedMs = 0;
  long lastReusedVisits = 0;
  long lastSimulations = 0;
};

AI::AI(int numOfMCTSSimulations, double uctConst, int numThreads)
    : impl_(std::make_unique<Impl>()) {
  impl_->rollouts = std::max(1, numOfMCTSSimulations);
  impl_->uctConst = uctConst;
  unsigned hw = std::thread::hardware_concurrency();
  if (hw == 0)
    hw = 1;
  const int autoThreads = static_cast<int>(std::min(hw, 4u));
  const int want = numThreads > 0 ? std::min(numThreads, 8) : autoThreads;
  impl_->threads = std::max(1, want);
}

AI::~AI() = default;

void AI::reset() {
  impl_->workers.clear();
  impl_->lastChosen = Move::none();
  impl_->lastReusedVisits = 0;
  impl_->lastSimulations = 0;
}

double AI::last_win_rate() const { return impl_->lastWinRate; }
long AI::last_elapsed_ms() const { return impl_->lastElapsedMs; }
int AI::num_threads() const { return impl_->threads; }
long AI::last_reused_visits() const { return impl_->lastReusedVisits; }
long AI::last_simulations() const { return impl_->lastSimulations; }

Move AI::choose_next_move(Game game, std::uint32_t seed,
                          const std::atomic<bool> *stop,
                          const ProgressFn &progress) {
  const auto t0 = std::chrono::steady_clock::now();
  Impl &im = *impl_;
  im.lastWinRate = 0.0;
  im.lastElapsedMs = 0;
  im.lastReusedVisits = 0;
  im.lastSimulations = 0;
  if (progress)
    progress(0.0);
  if (stop && stop->load())
    return Move::none();

  Rng mainRng(seed ^ 0x5bd1e995u);

  // heuristic: 每方第一步尽量直走（不搜索，直接返回）
  if (game.turn() < 2) {
    Pos nextPosition;
    if (choose_shortest_path_next_pawn_position(game, mainRng, nextPosition)) {
      const Pos cur = game.pawn_of_turn().position;
      if (nextPosition.col - cur.col == 0) {
        im.lastChosen = Move::pawn(nextPosition.row, nextPosition.col);
        im.lastWinRate = 1.0;
        im.lastElapsedMs = static_cast<long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0)
                .count());
        if (progress)
          progress(1.0);
        return im.lastChosen;
      }
    }
  }

  // 每条工作线程一棵独立搜索树：能复用上一棵树的子树就提为新根，否则重建。
  const int K = im.threads;
  if (static_cast<int>(im.workers.size()) != K)
    im.workers.resize(static_cast<std::size_t>(K));
  for (int i = 0; i < K; ++i) {
    if (!im.workers[i])
      im.workers[i] = std::make_unique<Impl::Worker>();
    Impl::Worker &w = *im.workers[i];
    w.rng.seed(seed + 0x9E3779B9u * static_cast<std::uint32_t>(i + 1));
    if (w.tree) {
      if (im.lastChosen.is_none() ||
          !w.tree->advance_root(im.lastChosen, game)) {
        w.tree.reset();
      } else {
        im.lastReusedVisits += w.tree->root() ? w.tree->root()->numSims : 0;
      }
    }
    if (!w.tree)
      w.tree =
          std::make_unique<MonteCarloTreeSearch>(game, im.uctConst, &w.rng);
  }

  // 根并行：把 rollouts 预算均分给各线程，每条线程独立搜索并上报进度。
  // 总模拟次数保持与档位一致（约 rollouts），墙钟耗时约降为单线程的 1/K。
  const int perWorkerRollouts = (im.rollouts + K - 1) / K;
  const int nSearch = 50;
  const int nBatch = (perWorkerRollouts + nSearch - 1) / nSearch; // ceil
  std::unique_ptr<std::atomic<int>[]> prog(new std::atomic<int>[K]);
  for (int i = 0; i < K; ++i)
    prog[i].store(0);
  std::mutex progMutex;
  int lastReported = -1;

  // 批间汇总各线程进度并回调（互斥串行化，回调可能从任意工作线程触发）。
  auto reportProgress = [&](int idx, int percent) {
    prog[idx].store(percent);
    if (!progress)
      return;
    std::lock_guard<std::mutex> lock(progMutex);
    int sum = 0;
    for (int i = 0; i < K; ++i)
      sum += prog[i].load();
    const int avg = sum / K;
    if (avg != lastReported) {
      lastReported = avg;
      progress(static_cast<double>(avg) / 100.0);
    }
  };

  auto runWorker = [&](int idx) {
    MonteCarloTreeSearch &tree = *im.workers[idx]->tree;
    for (int i = 0; i < nSearch; ++i) {
      if (stop && stop->load())
        break;
      tree.search(nBatch);
      reportProgress(idx, ((i + 1) * 100) / nSearch);
    }
  };

  if (K == 1) {
    runWorker(0); // 单线程直接跑，省去线程创建开销
  } else {
    std::vector<std::thread> pool;
    pool.reserve(static_cast<std::size_t>(K));
    for (int i = 0; i < K; ++i)
      pool.emplace_back(runWorker, i);
    for (std::thread &t : pool)
      t.join();
  }

  if (stop && stop->load()) {
    im.lastChosen = Move::none();
    im.lastElapsedMs =
        static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - t0)
                              .count());
    return Move::none();
  }

  long totalSims = 0;
  for (int i = 0; i < K; ++i)
    totalSims += im.workers[i]->tree->total_num_of_simulations();
  im.lastSimulations = totalSims;

  // 汇总各树根子节点的访问数与胜场：同一着法把各线程统计相加。
  struct Agg {
    Move move;
    long sims = 0;
    long wins = 0;
  };
  std::vector<Agg> agg;
  auto addAgg = [&](const Move &mv, int sims, int wins) {
    if (sims <= 0)
      return;
    for (Agg &a : agg) {
      if (a.move == mv) {
        a.sims += sims;
        a.wins += wins;
        return;
      }
    }
    agg.push_back({mv, sims, wins});
  };
  for (int i = 0; i < K; ++i) {
    MNode *root = im.workers[i]->tree->root();
    if (root == nullptr)
      continue;
    for (MNode *c : root->children)
      addAgg(c->move, c->numSims, c->numWins);
  }
  auto moveLess = [](const Move &a, const Move &b) {
    if (a.type != b.type)
      return static_cast<int>(a.type) < static_cast<int>(b.type);
    if (a.row != b.row)
      return a.row < b.row;
    return a.col < b.col;
  };
  const Agg *best = nullptr;
  for (const Agg &a : agg) {
    if (best == nullptr || a.sims > best->sims ||
        (a.sims == best->sims && a.wins > best->wins) ||
        (a.sims == best->sims && a.wins == best->wins &&
         moveLess(a.move, best->move)))
      best = &a;
  }
  Move bestMove = best ? best->move : Move::none();
  double winRate = 0.0;
  if (best && best->sims > 0)
    winRate = static_cast<double>(best->wins) / static_cast<double>(best->sims);
  if (bestMove.is_none()) {
    // 极端兜底（模拟数太少导致根未展开）：任取一个合法走子
    const std::vector<Pos> nextPositions = valid_next_position_tuples(game);
    if (nextPositions.empty())
      return Move::none();
    const Pos chosen = nextPositions[static_cast<std::size_t>(
        mainRng.random_index(static_cast<int>(nextPositions.size())))];
    bestMove = Move::pawn(chosen.row, chosen.col);
  }

  // heuristic: 开局前段或胜率过低时，若最佳着法是走子则限制在最短路里
  if (((game.turn() < 6 && game.pawn_of_turn().position.col == 4) ||
       winRate < 0.1) &&
      bestMove.type == MoveType::Pawn) {
    bool rightMove = false;
    const std::vector<Pos> nextPositions =
        choose_shortest_path_next_pawn_positions_thoroughly(game, mainRng);
    for (const Pos &np : nextPositions) {
      if (bestMove.row == np.row && bestMove.col == np.col) {
        rightMove = true;
        break;
      }
    }
    if (!rightMove && !nextPositions.empty()) {
      const Pos chosen = nextPositions[static_cast<std::size_t>(
          mainRng.random_index(static_cast<int>(nextPositions.size())))];
      bestMove = Move::pawn(chosen.row, chosen.col);
    }
  }

  // heuristic: 常见开局
  const Pos notTurnPos = game.pawn_of_not_turn().position;
  if (game.turn() < 5 && notTurnPos.col == 4 && notTurnPos.row == 6 &&
      mainRng.next_double() < 0.5) {
    const Move bestMoves[4] = {
        Move::horizontal_wall(5, 3),
        Move::horizontal_wall(5, 4),
        Move::vertical_wall(4, 3),
        Move::vertical_wall(4, 4),
    };
    bestMove = bestMoves[mainRng.random_index(4)];
  }
  if (game.turn() < 5 && notTurnPos.col == 4 && notTurnPos.row == 2 &&
      mainRng.next_double() < 0.5) {
    const Move bestMoves[4] = {
        Move::horizontal_wall(2, 3),
        Move::horizontal_wall(2, 4),
        Move::vertical_wall(3, 3),
        Move::vertical_wall(3, 4),
    };
    bestMove = bestMoves[mainRng.random_index(4)];
  }

  im.lastChosen = bestMove;
  im.lastWinRate = winRate;
  im.lastElapsedMs =
      static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0)
                            .count());
  if (progress)
    progress(1.0);
  return bestMove;
}

} // namespace qra
