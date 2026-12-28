#pragma once
// gorisanson/quoridor-ai（MIT，见同目录 LICENSE）的 C++ 直译：
//   game.js -> 规则与局面（Game / Board / Pawn / Pos）
//   ai.js   -> 启发式 MCTS（AI）
// 纯计算、无外部依赖，不再需要 Node 子进程。
//
// 坐标系与原 JS 版一致（注意与项目内核的 (x, y) 互为转置）：
//   * Pos{row, col}：row 向下 0..8，col 向右 0..8；
//   * pawn0 起点 (8,4)、目标 row 0；pawn1 起点 (0,4)、目标 row 8；
//   * 墙网格 8×8：horizontal/vertical 以 [row*8+col] 索引，row、col ∈ [0,7]；
//   * turn_ 是绝对手数（从 0 起），pawnIndexOfTurn = turn_ % 2。
#include <atomic>
#include <cstdint>
#include <functional>

namespace qra {

constexpr int kN = 9;
constexpr int kW = 8;

struct Pos {
  int row = 0;
  int col = 0;
};

enum class MoveType : std::uint8_t {
  None = 0,
  Pawn = 1,
  HorizontalWall = 2,
  VerticalWall = 3,
};

// 等价原 JS 着法元组 [[row,col], null, null] / [null,[row,col],null] /
// [null,null,[row,col]]
struct Move {
  MoveType type = MoveType::None;
  int row = 0;
  int col = 0;

  static Move none() { return {}; }
  static Move pawn(int row, int col) { return {MoveType::Pawn, row, col}; }
  static Move horizontal_wall(int row, int col) {
    return {MoveType::HorizontalWall, row, col};
  }
  static Move vertical_wall(int row, int col) {
    return {MoveType::VerticalWall, row, col};
  }
  bool is_none() const { return type == MoveType::None; }
  bool operator==(const Move &o) const {
    return type == o.type && row == o.row && col == o.col;
  }
  bool operator!=(const Move &o) const { return !(*this == o); }
};

// mulberry32：MctsAi 用它替换原 JS 的 Math.random；固定 seed 时结果可复现，
// 也用于与 JS 版按同一 seed 对拍。
class Rng {
public:
  explicit Rng(std::uint32_t seed = 0x1234567u) : state_(seed) {}
  void seed(std::uint32_t s) { state_ = s; }
  std::uint32_t next_u32();
  double next_double();    // [0, 1)
  int random_index(int n); // [0, n)

private:
  std::uint32_t state_;
};

struct Pawn {
  int index = 0;
  bool isHumanSide = false;
  bool isHumanPlayer = false;
  Pos position;
  int goalRow = 0;
  int numberOfLeftWalls = 10;
};

struct Board {
  Pawn pawns[2];
  std::uint8_t wallsH[kW * kW]{}; // [row*8+col] 是否已放横墙
  std::uint8_t wallsV[kW * kW]{}; // [row*8+col] 是否已放竖墙
};

struct Game {
  Board board;
  int winner = -1; // 胜方 pawn index（0/1），-1 未分胜负
  int turn_ = 0;   // 绝对手数

  std::uint8_t validNextWallsH[kW * kW]{};
  std::uint8_t validNextWallsV[kW * kW]{};
  std::uint8_t probableNextWallsH[kW * kW]{};
  std::uint8_t probableNextWallsV[kW * kW]{};
  std::uint8_t probableValidNextWallsH[kW * kW]{};
  std::uint8_t probableValidNextWallsV[kW * kW]{};
  bool probableValidNextWallsUpdated = false;
  std::uint8_t openWaysUD[kW * kN]{};         // [row*9+col] row 0..7, col 0..8
  std::uint8_t openWaysLR[kN * kW]{};         // [row*8+col] row 0..8, col 0..7
  std::uint8_t validNextPositions[kN * kN]{}; // [row*9+col]
  bool validNextPositionsUpdated = false;

  explicit Game(bool isHumanPlayerFirst = true);

  // 等价 JS Game.clone：完整复制，但丢弃 probableValidNextWalls 缓存。
  static Game clone(const Game &g);

  int turn() const { return turn_; }
  void set_turn(int t);
  int pawn_index_of_turn() const { return turn_ % 2; }
  int pawn_index_of_not_turn() const { return (turn_ + 1) % 2; }
  Pawn &pawn_of_turn() { return board.pawns[pawn_index_of_turn()]; }
  const Pawn &pawn_of_turn() const { return board.pawns[pawn_index_of_turn()]; }
  Pawn &pawn_of_not_turn() { return board.pawns[pawn_index_of_not_turn()]; }
  const Pawn &pawn_of_not_turn() const {
    return board.pawns[pawn_index_of_not_turn()];
  }

  // ---- 规则查询 / 修改（逐函数对应 game.js） ----
  bool is_valid_next_move_not_considering_other_pawn(int row, int col, int dr,
                                                     int dc) const;
  bool is_open_way(int row, int col, int dr, int dc) const;
  bool valid_next_position(int row, int col); // 触发缓存的 validNextPositions
  bool move_pawn(int row, int col, bool need_check = false);
  bool place_horizontal_wall(int row, int col, bool need_check = false);
  bool place_vertical_wall(int row, int col, bool need_check = false);
  bool do_move(const Move &m, bool need_check = false);
  bool is_possible_next_move(const Move &m);

  bool test_if_exist_paths_after_horizontal_wall(int row, int col);
  bool test_if_exist_paths_after_vertical_wall(int row, int col);

  static void set_walls_beside_pawn(std::uint8_t *h, std::uint8_t *v,
                                    const Pawn &pawn);

  void ensure_valid_next_positions();
  void ensure_probable_valid_next_walls();

private:
  void set_valid_next_positions_toward(int dr, int dc, int sub1dr, int sub1dc,
                                       int sub2dr, int sub2dc);
  bool test_if_adjacent_to_other_wall_for_horizontal_wall_left(int row,
                                                               int col) const;
  bool test_if_adjacent_to_other_wall_for_horizontal_wall_right(int row,
                                                                int col) const;
  bool test_if_adjacent_to_other_wall_for_horizontal_wall_middle(int row,
                                                                 int col) const;
  bool test_if_connected_on_two_points_for_horizontal_wall(int row,
                                                           int col) const;
  bool test_if_adjacent_to_other_wall_for_vertical_wall_top(int row,
                                                            int col) const;
  bool test_if_adjacent_to_other_wall_for_vertical_wall_bottom(int row,
                                                               int col) const;
  bool test_if_adjacent_to_other_wall_for_vertical_wall_middle(int row,
                                                               int col) const;
  bool test_if_connected_on_two_points_for_vertical_wall(int row,
                                                         int col) const;
  void adjust_probable_next_wall_after_horizontal_wall(int row, int col);
  void adjust_probable_next_wall_after_vertical_wall(int row, int col);
  bool exist_paths_to_goal_lines() const;
  bool exist_path_to_goal_line_for(const Pawn &p) const;
  bool dfs_path(int row, int col, int goalRow, std::uint8_t *visited) const;
};

// 启发式 MCTS，对应 ai.js 的 AI 类。
// choose_next_move 每次从新树开始搜索（与原 Node 子进程每步新建一棵树一致）；
// stop 非空时可在另一线程置 true 取消（在批次间生效）。
class AI {
public:
  using ProgressFn = std::function<void(double)>;

  AI(int numOfMCTSSimulations, double uctConst);

  // game 按值传入（内部会改缓存标志，但不改调用方棋盘）。
  Move choose_next_move(Game game, std::uint32_t seed,
                        const std::atomic<bool> *stop = nullptr,
                        const ProgressFn &progress = nullptr);

  double last_win_rate() const { return lastWinRate_; }
  long last_elapsed_ms() const { return lastElapsedMs_; }

private:
  int numOfMCTSSimulations_;
  double uctConst_;
  double lastWinRate_ = 0.0;
  long lastElapsedMs_ = 0;
};

} // namespace qra
