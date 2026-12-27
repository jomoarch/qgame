import QtQuick

// 墙棋棋盘视图：负责绘制棋盘/棋子/板子，并处理鼠标与键盘操作。
//
// 状态（全部来自桥接层上下文属性 game，规则判定一律走 C++ 内核）：
//   * mySeat 取 game.activeSeat：在线时为固定玩家座位，离线双人时随当前行棋方切换，
//     因此高亮色/合法落点/键位始终对应当前该走的一方，键位方向不翻转。
//   * 空格 切换「移动棋子 / 放置板子」，放板子时按 T 切换横竖（开局默认横向）。
//   * 移动状态：亮点 = 我方全部合法落点（内核 legal_moves）。
//       - 鼠标：点中亮点直接走子；
//       - 键盘：WASD / 方向键。按一步若落在亮点上直接走子；若那格是相邻的对方棋子，
//         进入"中转"状态（对方棋子变中转格），再按一次方向键跳向相邻落点
//         （规则：直跳畅通时只能直跳到正后方；直跳被墙或边界挡住时才可斜跳到两侧）；
//         第二段按回原位视为撤回操作；越界 / 被墙挡住的落点按非法处理（红字提示）。
//   * 放板子状态：鼠标在棋盘内时寻找最近十字点，预览绿色可行 / 红色不可行
//         （可行性与原因由 game.checkWall 调内核 can_place_wall 给出）。
//         预览板子固定为横条围绕十字点中心，移动鼠标时滑到新十字点，按 T 时旋转 90°。
//   * 平滑动画：普通走子一段；经对方中转先到对方格再到落点，两段；新放的墙弹入；
//     预览板子滑动 / 转向（出现时淡入缩放，不滑动）。
Item {
    id: bv

    // ---------------- 来自桥接层的只读状态 ----------------
    readonly property var board: game.board
    readonly property bool isPlayer: game.roomRole === 1
    readonly property int mySeat: game.activeSeat
    readonly property bool canAct: game.canAct
    readonly property bool started: game.started
    readonly property int status: (board && board.status !== undefined) ? board.status : 0
    readonly property int turn: (board && board.turn !== undefined) ? board.turn : 0
    // 只有"自己是玩家、对局进行中"才响应鼠标/键盘；观战者只读
    readonly property bool interactive: isPlayer && started && status === 0

    // ---------------- 棋盘几何 ----------------
    readonly property real sideLen: Math.min(width, height)
    readonly property real pad: sideLen * 0.040
    readonly property real gap: sideLen * 0.0185
    readonly property real cell: Math.max(1, (sideLen - 2 * pad - 8 * gap) / 9)
    readonly property real wt: Math.max(4, gap * 0.74)
    readonly property int animMs: 160

    function cellX(gx) {
        return pad + gx * (cell + gap);
    }
    function cellY(gy) {
        return pad + gy * (cell + gap);
    }
    function cellCenterX(gx) {
        return cellX(gx) + cell / 2;
    }
    function cellCenterY(gy) {
        return cellY(gy) + cell / 2;
    }
    // 十字点中心（横墙 / 竖墙都绕这个点居中；竖墙 = 横墙绕中心旋转 90°）
    function crossCenterX(wx) {
        return cellX(wx) + cell + gap / 2;
    }
    function crossCenterY(wy) {
        return cellY(wy) + cell + gap / 2;
    }
    function wallRect(x, y, dir) {
        var wx = cellX(x), wy = cellY(y);
        if (dir === 0) {
            return {
                x: wx,
                y: wy + cell + (gap - wt) / 2,
                w: 2 * cell + gap,
                h: wt
            };
        }
        return {
            x: wx + cell + (gap - wt) / 2,
            y: wy,
            w: wt,
            h: 2 * cell + gap
        };
    }

    // ---------------- 座位配色：座位 0 蓝 / 座位 1 橙 ----------------
    function seatAlpha(a) {
        return mySeat === 1 ? Qt.rgba(0.984, 0.573, 0.235, a) : Qt.rgba(0.376, 0.647, 0.980, a);
    }

    // ---------------- 交互状态 ----------------
    property int mode: 0          // 0 = 移动棋子，1 = 放置板子
    property int wallDir: 0       // 放板子朝向：0 = 横，1 = 竖
    property bool transit: false  // 键盘移动：已把对方棋子作为中转格

    property real mouseX: -1
    property real mouseY: -1
    property bool mouseInside: false

    property int hoverCellX: -1
    property int hoverCellY: -1
    property bool hoverOk: false
    property string hoverWhy: ""

    property bool previewActive: false
    property int previewX: 0
    property int previewY: 0
    property bool previewOk: false
    property string previewWhy: ""
    // 预览板子的滑动 / 旋转动画开关：刚出现时先关掉（直接定位到落点，
    // 由透明度与缩放动画出场），之后鼠标移到其它十字点 / 按 T 时才启用平滑过渡。
    property bool ghostAnimate: false

    // 放墙预览校验缓存：鼠标在同一十字点 / 朝向 / 同一棋局版本内移动时不重复
    // 调 game.checkWall（内核每次校验要做两次 9×9 BFS 连通性检查）。
    property int boardRevision: 0
    property int wallCheckCount: 0 // 实际调用 checkWall 的次数（诊断 / 测试用）
    property int wallCacheRev: -1
    property int wallCacheX: -1
    property int wallCacheY: -1
    property int wallCacheDir: -1
    property bool wallCacheOk: false
    property string wallCacheWhy: ""

    property string flashText: ""
    property int flashKind: 2

    // 棋子显示坐标（以格为单位，可为小数以便平滑动画）
    property real p0x: 4
    property real p0y: 0
    property real p1x: 4
    property real p1y: 8

    // 两段动画（经对方中转）状态
    property int viaSeat: -1
    property bool viaActive: false
    property int viaDestX: 0
    property int viaDestY: 0
    property int viaPhase: 0

    property bool buildingWalls: false

    // ---------------- 基本查询 ----------------
    function pawnPos(seat) {
        if (seat !== 0 && seat !== 1)
            return {
                x: -1,
                y: -1
            };
        if (!board || !board.pawns || board.pawns.length < 2)
            return {
                x: -1,
                y: -1
            };
        var p = board.pawns[seat];
        return {
            x: p[0],
            y: p[1]
        };
    }
    readonly property int myCellX: pawnPos(mySeat).x
    readonly property int myCellY: pawnPos(mySeat).y
    readonly property int oppCellX: pawnPos(1 - mySeat).x
    readonly property int oppCellY: pawnPos(1 - mySeat).y

    function isLegalTarget(x, y) {
        if (!board || !board.legal)
            return false;
        var list = board.legal;
        for (var i = 0; i < list.length; ++i) {
            if (list[i][0] === x && list[i][1] === y)
                return true;
        }
        return false;
    }

    // 某落点是否属于"从对方中转格再跳一步"的可达落点（用于中转状态高亮）
    function isSecondStep(x, y) {
        if (oppCellX < 0)
            return false;
        return Math.abs(oppCellX - x) + Math.abs(oppCellY - y) === 1;
    }

    // 两相邻格之间是否被墙挡住（用快照里的墙计算，用于判断能否踩上对方格中转）
    function edgeBlocked(x1, y1, x2, y2) {
        if (!board || !board.walls)
            return false;
        var walls = board.walls;
        var i, w;
        if (x1 === x2) {
            var yy = Math.min(y1, y2);
            for (i = 0; i < walls.length; ++i) {
                w = walls[i];
                if (w[2] === 0 && w[1] === yy && (w[0] === x1 || w[0] === x1 - 1))
                    return true;
            }
        } else if (y1 === y2) {
            var xx = Math.min(x1, x2);
            for (i = 0; i < walls.length; ++i) {
                w = walls[i];
                if (w[2] === 1 && w[0] === xx && (w[1] === y1 || w[1] === y1 - 1))
                    return true;
            }
        }
        return false;
    }

    // 鼠标位置 -> 格坐标（落在格间缝隙 / 棋盘外返回 null）
    function cellAt(mx, my) {
        if (mx < pad || my < pad || mx > sideLen - pad || my > sideLen - pad)
            return null;
        var step = cell + gap;
        var rx = (mx - pad) / step;
        var ry = (my - pad) / step;
        var ix = Math.floor(rx);
        var iy = Math.floor(ry);
        if (ix < 0 || iy < 0 || ix > 8 || iy > 8)
            return null;
        if ((rx - ix) * step > cell || (ry - iy) * step > cell)
            return null;
        return {
            x: ix,
            y: iy
        };
    }

    // 鼠标位置 -> 最近的十字点（墙坐标 0..7）
    function nearestCross(v) {
        var k = Math.round((v - pad - cell - gap / 2) / (cell + gap));
        return Math.max(0, Math.min(7, k));
    }

    function cellWhy(x, y) {
        var p0 = pawnPos(0), p1 = pawnPos(1);
        if ((p0.x === x && p0.y === y) || (p1.x === x && p1.y === y))
            return "该格已有棋子";
        var me = pawnPos(mySeat), op = pawnPos(1 - mySeat);
        if (me.x >= 0 && op.x >= 0 && Math.abs(me.x - op.x) + Math.abs(me.y - op.y) === 1 && Math.abs(op.x - x) + Math.abs(op.y - y) === 1) {
            var jx = 2 * op.x - me.x;
            var jy = 2 * op.y - me.y;
            if (x === jx && y === jy)
                return "被墙挡住了，不能直跳";
            // 对方棋子的侧格（斜落点）：只有直跳被墙或边界挡住时才允许
            if (isLegalTarget(jx, jy))
                return "直跳未被挡住，不能斜跳";
            return "被墙挡住了，不能斜跳";
        }
        return "不能移动到那里";
    }

    // 相邻对手时是否存在中转落点（第二段能落到的合法格，不含我方原位）
    function hasJumpTarget() {
        var me = pawnPos(mySeat);
        var op = pawnPos(1 - mySeat);
        var list = (board && board.legal) ? board.legal : [];
        for (var i = 0; i < list.length; ++i) {
            if (list[i][0] === me.x && list[i][1] === me.y)
                continue;
            if (Math.abs(list[i][0] - op.x) + Math.abs(list[i][1] - op.y) === 1)
                return true;
        }
        return false;
    }

    // 中转第二段按了非法方向时的提示原因
    function transitWhy(nx, ny) {
        if (nx < 0 || nx > 8 || ny < 0 || ny > 8)
            return "前方是棋盘边界";
        var me = pawnPos(mySeat);
        var op = pawnPos(1 - mySeat);
        if (Math.abs(nx - op.x) + Math.abs(ny - op.y) === 1) {
            var jx = 2 * op.x - me.x;
            var jy = 2 * op.y - me.y;
            if (nx === jx && ny === jy)
                return "直跳被墙或边界挡住，只能斜跳";
            if (isLegalTarget(jx, jy))
                return "直跳未被挡住，不能斜跳";
            return "被墙挡住了，不能斜跳";
        }
        return "不能跳到那里";
    }

    // 放墙可行性与原因：同一 (x, y, dir) 且棋局版本未变时复用上次结果
    function refreshWallCheck(x, y, dir) {
        if (wallCacheRev !== boardRevision || wallCacheX !== x || wallCacheY !== y || wallCacheDir !== dir) {
            var r = game.checkWall(x, y, dir);
            ++wallCheckCount;
            wallCacheOk = r.ok === true;
            wallCacheWhy = wallCacheOk ? "" : (r.why && r.why.length > 0 ? r.why : "不能放在这里");
            wallCacheX = x;
            wallCacheY = y;
            wallCacheDir = dir;
            wallCacheRev = boardRevision;
        }
        previewOk = wallCacheOk;
        previewWhy = wallCacheWhy;
    }

    // 鼠标悬停 / 板子预览刷新
    function refreshHover() {
        var wasPreview = previewActive; // 刷新前预览是否已显示（决定滑动动画）
        hoverCellX = -1;
        hoverCellY = -1;
        hoverOk = false;
        hoverWhy = "";
        previewActive = false;
        previewOk = false;
        previewWhy = "";

        if (!interactive || !mouseInside || !board)
            return;

        var mx = mouseX;
        var my = mouseY;

        if (mode === 0) {
            if (!canAct)
                return;
            var c = cellAt(mx, my);
            if (!c)
                return;
            hoverCellX = c.x;
            hoverCellY = c.y;
            hoverOk = isLegalTarget(c.x, c.y);
            if (!hoverOk)
                hoverWhy = cellWhy(c.x, c.y);
        } else {
            // 放板子：只有鼠标位于棋盘内才显示板子，寻找最近十字点
            if (mx < pad || mx > sideLen - pad || my < pad || my > sideLen - pad)
                return;
            var nx = nearestCross(mx);
            var ny = nearestCross(my);
            // 已经在预览中 → 动画滑到新十字点；刚出现 → 直接定位后淡入缩放
            ghostAnimate = wasPreview;
            previewActive = true;
            previewX = nx;
            previewY = ny;
            refreshWallCheck(previewX, previewY, wallDir);
            if (!wasPreview) {
                // 本帧定位完成后，再允许后续移动 / 转向走平滑动画
                Qt.callLater(function () {
                    if (bv.previewActive)
                        bv.ghostAnimate = true;
                });
            }
        }
    }

    // ---------------- 提示条文本 ----------------
    readonly property string baseHint: {
        if (!game.inGame)
            return "";
        if (!started)
            return "等待对手加入，对局即将开始…";
        if (status !== 0)
            return "对局已结束，可以重开或离开房间";
        if (!isPlayer)
            return "观战模式 · 只读，不能操作棋盘";
        if (game.aiThinking)
            return "电脑思考中… " + Math.round(game.aiProgress * 100) + "%";
        if (!canAct)
            return "等待对手走棋…";
        if (mode === 0) {
            if (transit)
                return "对方棋子已作为中转：再按一次方向键跳向亮点落点（直跳优先，被挡时可斜跳），按回原位可撤回";
            if (hoverCellX >= 0 && hoverOk)
                return "点击格子，移动到这里";
            if (hoverCellX >= 0 && !hoverOk)
                return hoverWhy;
            return "方向键 / WASD 走子，空格切换到放置板子；也可以直接点击亮点格";
        }
        if (previewActive) {
            if (previewOk)
                return "点击放置" + (wallDir === 0 ? "横墙" : "竖墙");
            return previewWhy;
        }
        return (wallDir === 0 ? "横向" : "竖向") + "板子 · 把鼠标移到棋盘上预览落点，T 切换横竖，空格切回移动";
    }
    readonly property int baseHintKind: {
        if (!game.inGame || !started || status !== 0 || !isPlayer || !canAct)
            return 0;
        if (mode === 0) {
            if (transit)
                return 1;
            if (hoverCellX >= 0)
                return hoverOk ? 1 : 2;
            return 0;
        }
        if (previewActive)
            return previewOk ? 1 : 2;
        return 0;
    }
    readonly property string hint: flashText.length > 0 ? flashText : baseHint
    readonly property int hintKind: flashText.length > 0 ? flashKind : baseHintKind

    readonly property bool cursorHand: interactive && ((mode === 0 && canAct && hoverCellX >= 0 && hoverOk) || (mode === 1 && previewActive && previewOk))

    function flashHint(text, kind) {
        flashText = text;
        flashKind = kind === undefined ? 2 : kind;
        flashTimer.restart();
    }
    Timer {
        id: flashTimer
        interval: 1700
        onTriggered: bv.flashText = ""
    }

    // ---------------- 棋子位置同步 + 两段动画 ----------------
    function setPawn(seat, x, y) {
        if (seat === 0) {
            p0x = x;
            p0y = y;
        } else {
            p1x = x;
            p1y = y;
        }
    }

    // 是否"经过对方棋子"的一步：起点与落点不相邻，但都与对方所在格正交相邻
    function isViaStep(cx, cy, tx, ty, ox, oy) {
        if (Math.abs(tx - cx) + Math.abs(ty - cy) <= 1)
            return false;
        if (Math.abs(ox - cx) + Math.abs(oy - cy) !== 1)
            return false;
        if (Math.abs(ox - tx) + Math.abs(oy - ty) !== 1)
            return false;
        return true;
    }

    function syncFromBoard() {
        if (!board || !board.pawns || board.pawns.length < 2)
            return;
        if (viaActive)
            return;  // 两段动画进行中，结束后统一对齐
        for (var s = 0; s < 2; ++s) {
            var tx = board.pawns[s][0];
            var ty = board.pawns[s][1];
            var cx = s === 0 ? p0x : p1x;
            var cy = s === 0 ? p0y : p1y;
            if (cx === tx && cy === ty)
                continue;
            var ox = board.pawns[1 - s][0];
            var oy = board.pawns[1 - s][1];
            if (isViaStep(Math.round(cx), Math.round(cy), tx, ty, ox, oy)) {
                // 第一段：先移动到对方所在格；随后由定时器接到第二段
                setPawn(s, ox, oy);
                viaSeat = s;
                viaDestX = tx;
                viaDestY = ty;
                viaPhase = 1;
                viaActive = true;
                viaTimer.restart();
            } else {
                setPawn(s, tx, ty);
            }
        }
    }

    Timer {
        id: viaTimer
        interval: bv.animMs
        repeat: false
        onTriggered: {
            if (bv.viaPhase === 1) {
                bv.setPawn(bv.viaSeat, bv.viaDestX, bv.viaDestY);
                bv.viaPhase = 2;
                viaTimer.restart();
            } else {
                bv.viaActive = false;
                bv.viaSeat = -1;
                bv.viaPhase = 0;
                bv.syncFromBoard();
                bv.refreshHover();
            }
        }
    }

    // ---------------- 已放置的墙（ListModel 增量同步，新墙播放弹入动画） ----------------
    ListModel {
        id: wallModel
    }

    // 快照里的墙按位图顺序排列（不一定按放置顺序），所以按"集合差异"增量同步：
    // 已有的墙保持原 delegate 不动，只给新出现的墙播放弹入动画。
    function wallMatches(m, w) {
        var owner = w.length >= 4 ? w[3] : 0;
        return m.wx === w[0] && m.wy === w[1] && m.wd === w[2] && m.wowner === owner;
    }
    function wallKey(x, y, dir, owner) {
        return x + "," + y + "," + dir + "," + owner;
    }
    function appendWall(w, anim) {
        wallModel.append({
            wx: w[0],
            wy: w[1],
            wd: w[2],
            wowner: w.length >= 4 ? w[3] : 0,
            wanim: anim
        });
    }
    function syncWalls() {
        if (buildingWalls)
            return;
        buildingWalls = true;
        var src = (board && board.walls) ? board.walls : [];
        var i, k, w;
        // 1) 删除模型里已不存在的墙（重开 / 换局 / 切换观战快照）
        var have = {};
        for (i = 0; i < src.length; ++i) {
            w = src[i];
            have[wallKey(w[0], w[1], w[2], w.length >= 4 ? w[3] : 0)] = true;
        }
        for (i = wallModel.count - 1; i >= 0; --i) {
            var m = wallModel.get(i);
            if (!have[wallKey(m.wx, m.wy, m.wd, m.wowner)])
                wallModel.remove(i);
        }
        // 2) 追加新出现的墙
        var now = {};
        for (i = 0; i < wallModel.count; ++i) {
            var e = wallModel.get(i);
            now[wallKey(e.wx, e.wy, e.wd, e.wowner)] = true;
        }
        for (k = 0; k < src.length; ++k) {
            w = src[k];
            var key = wallKey(w[0], w[1], w[2], w.length >= 4 ? w[3] : 0);
            if (!now[key]) {
                appendWall(w, true);
                now[key] = true;
            }
        }
        buildingWalls = false;
    }

    // ---------------- 新对局 / 重置 ----------------
    function resetForNewGame() {
        transit = false;
        mode = 0;
        wallDir = 0;  // 开局板子默认横向
        viaTimer.stop();
        viaActive = false;
        viaSeat = -1;
        viaPhase = 0;
        flashText = "";
        flashTimer.stop();
        hoverCellX = -1;
        hoverCellY = -1;
        previewActive = false;
        syncFromBoard();
        refreshHover();
        forceActiveFocus();
    }

    // ---------------- 操作 ----------------
    function notTurnWhy() {
        if (!started)
            return "对局尚未开始";
        if (status !== 0)
            return "对局已结束";
        if (!isPlayer)
            return "观战者不能操作棋盘";
        if (turn !== mySeat)
            return "还没轮到你";
        return "当前不能操作";
    }

    function validateTransit() {
        if (!transit)
            return;
        if (!canAct || !board || mySeat < 0) {
            transit = false;
            return;
        }
        var me = pawnPos(mySeat), op = pawnPos(1 - mySeat);
        if (Math.abs(me.x - op.x) + Math.abs(me.y - op.y) !== 1 || edgeBlocked(me.x, me.y, op.x, op.y)) {
            transit = false;
        }
    }

    function doMove(x, y) {
        transit = false;
        flashText = "";
        if (!game.movePawn(x, y)) {
            flashHint("无法移动到该格", 2);
            refreshHover();
        }
    }

    function doPlaceWall(x, y, dir) {
        if (!game.placeWall(x, y, dir)) {
            flashHint("无法在这里放置板子", 2);
            refreshHover();
        }
    }

    function toggleMode() {
        transit = false;
        flashText = "";
        mode = mode === 0 ? 1 : 0;
        refreshHover();
    }

    function dirForKey(key) {
        switch (key) {
        case Qt.Key_W:
        case Qt.Key_Up:
            return [0, -1];
        case Qt.Key_S:
        case Qt.Key_Down:
            return [0, 1];
        case Qt.Key_A:
        case Qt.Key_Left:
            return [-1, 0];
        case Qt.Key_D:
        case Qt.Key_Right:
            return [1, 0];
        }
        return null;
    }

    // 键盘走一步或跳一步
    function stepKey(dx, dy) {
        if (!canAct) {
            flashHint(notTurnWhy(), 2);
            return;
        }
        var me = pawnPos(mySeat);
        var op = pawnPos(1 - mySeat);

        if (transit) {
            // 第二段：从对方棋子跳向相邻落点
            var nx = op.x + dx;
            var ny = op.y + dy;
            if (nx === me.x && ny === me.y) {
                transit = false;
                flashHint("已撤回，未移动", 0);
                return;
            }
            if (isLegalTarget(nx, ny)) {
                doMove(nx, ny);
                return;
            }
            flashHint(transitWhy(nx, ny), 2);
            return;
        }

        var cx = me.x + dx;
        var cy = me.y + dy;
        if (cx === op.x && cy === op.y) {
            // 相邻的对方棋子：作为中转格（先确认直跳或斜跳至少有一个落点）
            if (edgeBlocked(me.x, me.y, cx, cy)) {
                flashHint("中间有墙，不能越过对方", 2);
                return;
            }
            if (!hasJumpTarget()) {
                flashHint("对方棋子挡住了去路，无法跳过", 2);
                return;
            }
            transit = true;
            flashText = "";
            return;
        }
        if (isLegalTarget(cx, cy)) {
            doMove(cx, cy);
            return;
        }
        if (cx < 0 || cx > 8 || cy < 0 || cy > 8) {
            flashHint("前方是棋盘边界", 2);
            return;
        }
        flashHint("不能移动到那里", 2);
    }

    function handleKey(event) {
        if (event.isAutoRepeat)
            return true;
        var k = event.key;
        if (k === Qt.Key_Space) {
            if (!interactive)
                return false;
            toggleMode();
            return true;
        }
        if (!interactive)
            return false;
        if (k === Qt.Key_Escape && transit) {
            transit = false;
            flashText = "";
            return true;
        }
        if (mode === 1) {
            // 放板子状态：T 切换横竖
            if (k === Qt.Key_T) {
                wallDir = 1 - wallDir;
                flashText = "";
                refreshHover();
                return true;
            }
            return false;
        }
        var d = dirForKey(k);
        if (!d)
            return false;
        stepKey(d[0], d[1]);
        return true;
    }

    function handleClick() {
        if (!interactive)
            return;
        if (mode === 0) {
            if (!canAct) {
                flashHint(notTurnWhy(), 2);
                return;
            }
            var c = cellAt(mouseX, mouseY);
            if (!c)
                return;
            if (isLegalTarget(c.x, c.y)) {
                doMove(c.x, c.y);
            } else {
                flashHint(cellWhy(c.x, c.y), 2);
            }
        } else {
            if (!previewActive)
                return;
            if (!previewOk) {
                flashHint(previewWhy, 2);
                return;
            }
            doPlaceWall(previewX, previewY, wallDir);
        }
    }

    // ---------------- 生命周期与事件 ----------------
    focus: true
    Keys.onPressed: event => {
        if (handleKey(event))
            event.accepted = true;
    }

    Component.onCompleted: {
        syncFromBoard();
        syncWalls();
        refreshHover();
        forceActiveFocus();
    }

    onVisibleChanged: if (visible)
        forceActiveFocus()
    onWidthChanged: refreshHover()
    onHeightChanged: refreshHover()

    Connections {
        target: game
        function onBoardChanged() {
            ++bv.boardRevision;
            bv.syncFromBoard();
            bv.syncWalls();
            bv.validateTransit();
            bv.refreshHover();
        }
        function onGameReset() {
            ++bv.boardRevision;
            bv.resetForNewGame();
        }
        function onRoomChanged() {
            ++bv.boardRevision;
            bv.validateTransit();
            bv.refreshHover();
            if (game.inGame)
                bv.forceActiveFocus();
        }
        function onOfflineKindChanged() {
            ++bv.boardRevision;
            bv.resetForNewGame();
            bv.forceActiveFocus();
        }
        function onConnectionChanged() {
            ++bv.boardRevision;
            bv.validateTransit();
            bv.refreshHover();
        }
    }

    // ---------------------------------------------------------------- 绘制
    // 1) 格子
    Repeater {
        model: 81
        Rectangle {
            id: cellItem
            required property int index
            readonly property int gx: index % 9
            readonly property int gy: Math.floor(index / 9)
            x: bv.cellX(gx)
            y: bv.cellY(gy)
            width: bv.cell
            height: bv.cell
            radius: bv.cell * 0.16
            gradient: Gradient {
                GradientStop {
                    position: 0.0
                    color: "#223047"
                }
                GradientStop {
                    position: 1.0
                    color: "#182334"
                }
            }
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.05)

            // 底线提示：第 0 行是座位 1 的目标，第 8 行是座位 0 的目标
            Rectangle {
                anchors.fill: parent
                radius: parent.radius
                color: cellItem.gy === 0 ? Qt.rgba(0.984, 0.573, 0.235, 0.10) : cellItem.gy === 8 ? Qt.rgba(0.376, 0.647, 0.980, 0.10) : "transparent"
            }
        }
    }

    // 2) 悬停格高亮（移动状态）
    Rectangle {
        visible: bv.interactive && bv.mode === 0 && bv.hoverCellX >= 0
        x: bv.cellX(Math.max(0, bv.hoverCellX))
        y: bv.cellY(Math.max(0, bv.hoverCellY))
        width: bv.cell
        height: bv.cell
        radius: bv.cell * 0.16
        color: bv.hoverOk ? bv.seatAlpha(0.22) : Qt.rgba(1, 1, 1, 0.06)
        border.width: 1.5
        border.color: bv.hoverOk ? bv.seatAlpha(0.95) : Qt.rgba(1, 1, 1, 0.10)
        z: 1
    }

    // 3) 可走落点（移动状态）
    Repeater {
        model: (bv.mode === 0 && bv.canAct && bv.interactive && bv.board && bv.board.legal) ? bv.board.legal : []
        Rectangle {
            id: dot
            required property var modelData
            readonly property int gx: modelData[0]
            readonly property int gy: modelData[1]
            readonly property bool secondStep: bv.transit && bv.isSecondStep(gx, gy)
            x: bv.cellCenterX(gx) - width / 2
            y: bv.cellCenterY(gy) - height / 2
            width: bv.cell * 0.30
            height: width
            radius: width / 2
            color: bv.seatAlpha(0.24)
            z: 1.2

            Rectangle {
                anchors.centerIn: parent
                width: bv.cell * 0.135
                height: width
                radius: width / 2
                color: bv.seatAlpha(0.95)
            }
            // 中转状态下，强调"从对方格再跳一步"的落点
            Rectangle {
                visible: dot.secondStep
                anchors.centerIn: parent
                width: parent.width * 1.4
                height: width
                radius: width / 2
                color: "transparent"
                border.width: 2
                border.color: bv.seatAlpha(0.9)
                SequentialAnimation on opacity {
                    loops: Animation.Infinite
                    NumberAnimation {
                        from: 1.0
                        to: 0.25
                        duration: 550
                        easing.type: Easing.InOutQuad
                    }
                    NumberAnimation {
                        from: 0.25
                        to: 1.0
                        duration: 550
                        easing.type: Easing.InOutQuad
                    }
                }
            }
        }
    }

    // 4) 中转状态：光圈标在对方棋子上
    Rectangle {
        visible: bv.transit && bv.oppCellX >= 0
        x: bv.cellX(Math.max(0, bv.oppCellX)) - 2
        y: bv.cellY(Math.max(0, bv.oppCellY)) - 2
        width: bv.cell + 4
        height: width
        radius: bv.cell * 0.20
        color: "transparent"
        border.width: 2.5
        border.color: bv.seatAlpha(0.95)
        z: 3
        SequentialAnimation on opacity {
            loops: Animation.Infinite
            NumberAnimation {
                from: 1.0
                to: 0.35
                duration: 600
                easing.type: Easing.InOutQuad
            }
            NumberAnimation {
                from: 0.35
                to: 1.0
                duration: 600
                easing.type: Easing.InOutQuad
            }
        }
    }

    // 5) 已放置的板子：座位 0 蓝、座位 1 橙
    Repeater {
        model: wallModel
        Rectangle {
            id: wallItem
            required property int wx
            required property int wy
            required property int wd
            required property int wowner
            required property bool wanim
            readonly property var rc: bv.wallRect(wx, wy, wd)
            x: rc.x
            y: rc.y
            width: rc.w
            height: rc.h
            radius: bv.wt / 2
            opacity: 0
            scale: 0.55
            gradient: Gradient {
                orientation: wallItem.wd === 0 ? Gradient.Vertical : Gradient.Horizontal
                GradientStop {
                    position: 0.0
                    color: wallItem.wowner === 0 ? "#bfdbfe" : "#fed7aa"
                }
                GradientStop {
                    position: 0.45
                    color: wallItem.wowner === 0 ? "#60a5fa" : "#fb923c"
                }
                GradientStop {
                    position: 1.0
                    color: wallItem.wowner === 0 ? "#2563eb" : "#c2410c"
                }
            }
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.32)
            z: 2.5

            ParallelAnimation {
                id: appear
                NumberAnimation {
                    target: wallItem
                    property: "opacity"
                    from: 0
                    to: 1
                    duration: 160
                    easing.type: Easing.OutQuad
                }
                NumberAnimation {
                    target: wallItem
                    property: "scale"
                    from: 0.55
                    to: 1
                    duration: 230
                    easing.type: Easing.OutBack
                    easing.overshoot: 1.3
                }
            }
            Component.onCompleted: {
                if (wanim) {
                    appear.start();
                } else {
                    opacity = 1;
                    scale = 1;
                }
            }
        }
    }

    // 6) 板子预览（绿色可行 / 红色不可行）
    //    始终用"横条"尺寸放到十字点中心，竖向 = rotation 90°：
    //    移动鼠标只需滑动 x/y，按 T 只需旋转 rotation，两者都能平滑动画。
    Rectangle {
        id: ghost
        objectName: "previewGhost"
        readonly property real len: 2 * bv.cell + bv.gap
        width: len
        height: bv.wt
        radius: bv.wt / 2
        x: bv.crossCenterX(bv.previewX) - width / 2
        y: bv.crossCenterY(bv.previewY) - height / 2
        rotation: bv.wallDir === 1 ? 90 : 0
        transformOrigin: Item.Center
        opacity: bv.previewActive ? 1 : 0
        visible: opacity > 0.01
        scale: bv.previewActive ? 1 : 0.85
        color: bv.previewOk ? Qt.rgba(0.11, 0.73, 0.45, 0.55) : Qt.rgba(0.96, 0.25, 0.37, 0.50)
        border.width: 1.4
        border.color: bv.previewOk ? Qt.rgba(0.52, 0.93, 0.78, 0.95) : Qt.rgba(1.0, 0.67, 0.73, 0.95)
        z: 4

        // 滑动到新十字点
        Behavior on x {
            enabled: bv.ghostAnimate
            NumberAnimation {
                duration: 130
                easing.type: Easing.OutCubic
            }
        }
        Behavior on y {
            enabled: bv.ghostAnimate
            NumberAnimation {
                duration: 130
                easing.type: Easing.OutCubic
            }
        }
        // 按 T 切横竖：绕中心旋转 90°（0 ↔ 90）
        Behavior on rotation {
            enabled: bv.ghostAnimate
            NumberAnimation {
                duration: 180
                easing.type: Easing.OutCubic
            }
        }
        // 出现淡入、移出棋盘淡出，并带一点放大回弹
        Behavior on opacity {
            NumberAnimation {
                duration: 120
                easing.type: Easing.OutQuad
            }
        }
        Behavior on scale {
            NumberAnimation {
                duration: 170
                easing.type: Easing.OutBack
                easing.overshoot: 1.15
            }
        }
    }

    // 7) 棋子（平滑动画：x/y 绑定到 p?x/p?y，由 Behavior 产生过渡）
    Pawn {
        id: pawn0
        diameter: bv.cell * 0.64
        seatOne: false
        active: bv.started && bv.status === 0 && bv.turn === 0
        x: bv.cellCenterX(bv.p0x) - width / 2
        y: bv.cellCenterY(bv.p0y) - height / 2
        z: bv.viaActive && bv.viaSeat === 0 ? 6 : 4
        Behavior on x {
            NumberAnimation {
                duration: bv.animMs
                easing.type: Easing.OutCubic
            }
        }
        Behavior on y {
            NumberAnimation {
                duration: bv.animMs
                easing.type: Easing.OutCubic
            }
        }
    }
    Pawn {
        id: pawn1
        diameter: bv.cell * 0.64
        seatOne: true
        active: bv.started && bv.status === 0 && bv.turn === 1
        x: bv.cellCenterX(bv.p1x) - width / 2
        y: bv.cellCenterY(bv.p1y) - height / 2
        z: bv.viaActive && bv.viaSeat === 1 ? 6 : 4
        Behavior on x {
            NumberAnimation {
                duration: bv.animMs
                easing.type: Easing.OutCubic
            }
        }
        Behavior on y {
            NumberAnimation {
                duration: bv.animMs
                easing.type: Easing.OutCubic
            }
        }
    }

    // 8) 鼠标交互层
    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        cursorShape: bv.cursorHand ? Qt.PointingHandCursor : Qt.ArrowCursor
        z: 10

        // 鼠标一动就清掉上一次的瞬时红字提示，让悬停/预览信息立即接管
        function clearFlash() {
            if (bv.flashText.length > 0) {
                bv.flashText = "";
                flashTimer.stop();
            }
        }
        onEntered: {
            bv.mouseInside = true;
            bv.mouseX = mouseX;
            bv.mouseY = mouseY;
            clearFlash();
            bv.refreshHover();
        }
        onExited: {
            bv.mouseInside = false;
            bv.hoverCellX = -1;
            bv.hoverCellY = -1;
            bv.previewActive = false;
        }
        onPositionChanged: mouse => {
            bv.mouseInside = true;
            bv.mouseX = mouse.x;
            bv.mouseY = mouse.y;
            clearFlash();
            bv.refreshHover();
        }
        onClicked: mouse => {
            bv.mouseInside = true;
            bv.mouseX = mouse.x;
            bv.mouseY = mouse.y;
            clearFlash();
            bv.refreshHover();
            bv.handleClick();
        }
    }
}
