# quoridor-ai (C++ port)

`quoridor_ai.hpp` / `quoridor_ai.cpp` 是 [gorisanson/quoridor-ai](https://github.com/gorisanson/quoridor-ai)
（MIT，见 `LICENSE`）中 `src/js/game.js` 与 `src/js/ai.js` 的 C++ 直译版，
去掉了浏览器 / Node 依赖，由 `src/ui/ai_adapter.cpp` 的 `MctsAi` 进程内直接调用。

- `qra::Game` / `qra::Board` / `qra::Pawn`：规则与局面（对应 `game.js`）。
  坐标与 JS 版一致：`Pos{row, col}`，`pawn0` 从 row8 到 row0（对应项目内核座位 1），
  `pawn1` 从 row0 到 row8（对应座位 0）。
- `qra::AI`：启发式 MCTS（对应 `ai.js` 的 `AI` + `MonteCarloTreeSearch`），
  保留原版的候选墙剪枝、最短 / 最长路启发式与常见开局策略。
- `qra::Rng`：mulberry32，替换原 `Math.random`，固定 seed 可复现。

与原 JS 版的差异仅在于随机数生成器（不再逐位等同 `Math.random`）；
按同一 seed 对拍时，多个开局 / 中局 / 残局局面的选点与胜率与原 JS 版逐位一致。
`tests/test_ai_adapter.cpp` 负责规则对拍与引擎选着测试。
