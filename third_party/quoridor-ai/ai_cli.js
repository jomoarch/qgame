'use strict';
// gorisanson/quoridor-ai 的 Node 命令行包装：
//   从 stdin 读一行 JSON 命令，逐行向 stdout 输出进度与最终结果，随后退出。
//   命令格式：{"cmd":"choose","rollouts":20000,"uctConst":0.2,
//              "firstSeat":0,"seat":0,"history":[{"t":"m","x":4,"y":1}, ...]}
//   输出：{"type":"progress","value":0..1}
//         {"type":"result","ok":true,"move":[[row,col],null,null],"winRate":...,"ms":...}
//         {"type":"result","ok":false,"error":"..."}
// 分批调用 MonteCarloTreeSearch.prototype.search，以便父进程随时终止或发 stop。
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const engineDir = __dirname;
const engineSrc = ['game.js', 'ai.js']
                      .map(f => fs.readFileSync(path.join(engineDir, f), 'utf8'))
                      .join('\n;\n');

// importScripts 等价：把 game.js / ai.js 与本入口拼成同一脚本执行，
// 让顶层 class / function 处于同一词法作用域。
const cliSrc = `
'use strict';
console.log = function () {}; // 引擎调试输出不得污染 stdout 的 JSON 协议
globalThis.qrStopped = false;
globalThis.qrEmit = function (obj) {
  process.stdout.write(JSON.stringify(obj) + '\\n');
};
globalThis.qrStop = function () { globalThis.qrStopped = true; };

function buildGame(cmd) {
  const g = new Game(true);
  // game.js 的 pawn0 从 row8 出发（目标 row0），对应我方座位 1；
  // pawn1 从 row0 出发（目标 row8），对应我方座位 0。
  // 它的 _turn 是绝对手数且 pawnIndexOfTurn = turn % 2，
  // 因此开局设为 1 - firstSeat，使双方回合顺序与我方一致。
  g.turn = 1 - cmd.firstSeat;
  const hist = cmd.history || [];
  for (let i = 0; i < hist.length; ++i) {
    const a = hist[i];
    let move;
    if (a.t === 'm') {
      move = [[a.y, a.x], null, null];
    } else if (a.t === 'w') {
      move = a.d === 0 ? [null, [a.y, a.x], null] : [null, null, [a.y, a.x]];
    } else {
      globalThis.qrEmit({type:'result', ok:false, error:'unsupported action: ' + a.t});
      return null;
    }
    if (!g.doMove(move, true)) {
      globalThis.qrEmit({type:'result', ok:false, error:'replay failed at ply ' + i});
      return null;
    }
    if (g.winner !== null) {
      globalThis.qrEmit({type:'result', ok:false, error:'game already finished at ply ' + i});
      return null;
    }
  }
  if (g.pawnIndexOfTurn !== 1 - cmd.seat) {
    globalThis.qrEmit({type:'result', ok:false, error:'turn/seat mismatch'});
    return null;
  }
  return g;
}

globalThis.qrRunCommand = async function (cmd) {
  const d0 = new Date();
  const game = buildGame(cmd);
  if (!game)
    return;

  const rollouts = Math.max(100, Math.min(400000, Number(cmd.rollouts) || 20000));
  const uctConst = Number(cmd.uctConst) > 0 ? Number(cmd.uctConst) : 0.2;

  // 与 AI.chooseNextMove 一致：开局第一步沿最短路直行
  if (game.turn < 2) {
    const nextPosition = AI.chooseShortestPathNextPawnPosition(game);
    const pawnMoveTuple = nextPosition.getDisplacementPawnMoveTupleFrom(game.pawnOfTurn.position);
    if (pawnMoveTuple[1] === 0) {
      const move = [[nextPosition.row, nextPosition.col], null, null];
      globalThis.qrEmit({type:'progress', value:1});
      globalThis.qrEmit({type:'result', ok:true, move:move, winRate:1,
                         ms:(new Date()).getTime() - d0.getTime()});
      return;
    }
  }

  const mcts = new MonteCarloTreeSearch(game, uctConst);
  const nBatches = 50;
  const nBatch = Math.ceil(rollouts / nBatches);
  for (let i = 0; i < nBatches && !globalThis.qrStopped; ++i) {
    mcts.search(nBatch);
    globalThis.qrEmit({type:'progress', value:(i + 1) / nBatches});
    await new Promise(resolve => setImmediate(resolve));
  }
  if (globalThis.qrStopped) {
    globalThis.qrEmit({type:'stopped'});
    return;
  }

  const best = mcts.selectBestMove();
  let bestMove = best.move;
  const winRate = best.winRate;

  // 与 AI.chooseNextMove 的后处理启发式保持一致
  if (((game.turn < 6 && game.pawnOfTurn.position.col === 4) || winRate < 0.1) &&
      bestMove[0] !== null) {
    let rightMove = false;
    const nextPositions = AI.chooseShortestPathNextPawnPositionsThoroughly(game);
    for (const nextPosition of nextPositions) {
      if (bestMove[0][0] === nextPosition.row && bestMove[0][1] === nextPosition.col) {
        rightMove = true;
        break;
      }
    }
    if (!rightMove) {
      const nextPosition = randomChoice(nextPositions);
      bestMove = [[nextPosition.row, nextPosition.col], null, null];
    }
  }
  if (game.turn < 5 && game.pawnOfNotTurn.position.col === 4 &&
      game.pawnOfNotTurn.position.row === 6 && Math.random() < 0.5) {
    bestMove = randomChoice([
      [null, [5, 3], null], [null, [5, 4], null],
      [null, null, [4, 3]], [null, null, [4, 4]]
    ]);
  }
  if (game.turn < 5 && game.pawnOfNotTurn.position.col === 4 &&
      game.pawnOfNotTurn.position.row === 2 && Math.random() < 0.5) {
    bestMove = randomChoice([
      [null, [2, 3], null], [null, [2, 4], null],
      [null, null, [3, 3]], [null, null, [3, 4]]
    ]);
  }

  globalThis.qrEmit({type:'result', ok:true, move:bestMove, winRate:winRate,
                     ms:(new Date()).getTime() - d0.getTime()});
};
`;

vm.runInThisContext(engineSrc + '\n;\n' + cliSrc,
                    {filename: 'quoridor-ai-cli.js'});

const readline = require('readline');
const rl = readline.createInterface({input: process.stdin, crlfDelay: Infinity});
let running = false;
rl.on('line', line => {
  if (running) {
    globalThis.qrStop();
    return;
  }
  if (!line.trim())
    return;
  let cmd;
  try {
    cmd = JSON.parse(line);
  } catch (e) {
    globalThis.qrEmit({type:'result', ok:false, error:'invalid JSON: ' + e.message});
    return;
  }
  if (cmd.cmd === 'stop') {
    process.exit(0);
  }
  running = true;
  Promise.resolve(globalThis.qrRunCommand(cmd))
      .catch(err => globalThis.qrEmit({type:'result', ok:false, error:String(err)}))
      .then(() => process.exit(0));
});
