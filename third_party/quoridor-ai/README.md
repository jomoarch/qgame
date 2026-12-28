# quoridor-ai (C++ port)

`quoridor_ai.hpp` / `quoridor_ai.cpp` 是 [gorisanson/quoridor-ai](https://github.com/gorisanson/quoridor-ai)
（MIT，见 `LICENSE`）中 `src/js/game.js` 与 `src/js/ai.js` 的 C++ 直译版，
去掉了浏览器 / Node 依赖，由 `src/ui/ai_adapter.cpp` 的 `MctsAi` 进程内直接调用。

- `qra::Game` / `qra::Board` / `qra::Pawn`：规则与局面（对应 `game.js`）。
  坐标与 JS 版一致：`Pos{row, col}`，`pawn0` 从 row8 到 row0（对应项目内核座位 1），
  `pawn1` 从 row0 到 row8（对应座位 0）。
- `qra::AI`：启发式 MCTS（对应 `ai.js` 的 `AI` + `MonteCarloTreeSearch`），
  保留原版的候选墙剪枝、最短 / 最长路启发式与常见开局策略，并做了三项强化：
  1. **跨步搜索树复用**：同一盘棋连续调用时，把「我方上一步 → 对手应手」对应的
     孙节点提升为新根并保留其子树（`choose_next_move` 内部自动匹配局面，
     换局 / 悔棋 / `reset()` 自动重建）；
  2. **根并行**：每个工作线程维护独立搜索树与 RNG，`rollouts` 预算均分到各线程，
     结束后按根子节点的访问数 / 胜场汇总选着（默认线程数 = 硬件线程数，最多 4）；
  3. **rollout 定向放墙**：只从能挡住对手当前最短路（并尽量不挡自己）的候选墙里选，
     放墙概率随双方最短距离差自适应（领先多走、落后多堵）。
- `qra::Rng`：mulberry32，替换原 `Math.random`，固定 seed 可复现。

与原 JS 版的差异：观感之外，rollout 策略与搜索并行方式已改动，不再与 JS 版逐位一致；
规则层（走子落点、跳跃、合法墙）仍与 JS 版完全一致。
`tests/test_ai_adapter.cpp` 负责规则对拍、引擎选着、树复用与多线程预算测试。
