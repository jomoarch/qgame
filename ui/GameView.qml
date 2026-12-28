import QtQuick

// 对局界面：房间头部（离开 / 房间名 / 身份 / 回合横幅）+ 棋盘卡片 + 右侧信息栏。
Item {
    id: gv

    readonly property var board: game.board
    readonly property int status: (board && board.status !== undefined) ? board.status : 0
    readonly property int turn: (board && board.turn !== undefined) ? board.turn : 0
    readonly property int winner: (board && board.winner !== undefined) ? board.winner : -1
    readonly property var wallsLeft: (board && board.wallsLeft !== undefined) ? board.wallsLeft : [10, 10]

    readonly property bool isOffline: game.offlineKind !== 0
    readonly property bool isLocal2P: game.offlineKind === 1
    readonly property bool isVsAi: game.offlineKind === 2

    readonly property string rulesText: {
        var lead = isVsAi ? ("人机对战：你与电脑轮流操作，每局先手随机决定；当前难度「" + game.aiLevelName + "」，可在侧栏切换（入门使用内置引擎，普通/强/大师使用 MCTS 引擎）。\n") : isLocal2P ? "本地双人：两人共用同一页面轮流操作，蓝方 / 橙方按当前回合高亮，键位作用相同（棋盘不翻转）。\n" : "";
        var seats = isLocal2P ? "蓝墙 = 蓝方，橙墙 = 橙方" : "蓝墙 = 座位 1，橙墙 = 座位 2";
        if (compactSide)
            return "规则：9×9 棋盘，每人 10 面墙，先到对侧底线者胜。\n操作：空格切换「走子 / 放墙」，T 切横竖；" + seats + "；" + (isOffline ? "重开随机先手。" : "认输单方生效，重开需双方确认。");
        return lead + "标准 Quoridor：9×9 棋盘，每人 10 面墙，先到对侧底线者胜；禁止用墙封死任一方。\n" + "操作：空格切换「移动棋子 / 放置板子」；移动时用 WASD 或方向键，与对方紧邻时越过对方直跳到身后一格，直跳被墙或边界挡住时才可斜跳到对方两侧，按回原位即撤回；" + "放板子时把鼠标移到棋盘上找最近十字点，T 切换横竖。\n" + seats + "；预览绿色可行、红色不可行。\n" + (isOffline ? "认输：单方点击立即生效；重开：立即重新随机先手。" : "认输：单方点击立即生效；重开：需双方各点一次「重开」确认；每局先手随机决定。");
    }

    readonly property real sideW: 292
    readonly property real colGap: 24
    readonly property real headH: 44
    readonly property real cardSize: Math.max(220, Math.min(width - sideW - colGap, height - headH - 16, 660))
    // 窗口高度较小时收紧侧栏间距，保证整列内容仍能完整显示
    readonly property bool compactSide: height < 620

    function seatName(seat) {
        var n = seat === 0 ? game.seat0Name : game.seat1Name;
        return (n && n.length > 0) ? n : ("座位 " + (seat + 1));
    }

    function activateFocus() {
        boardView.forceActiveFocus();
    }

    // ---------------- 回合横幅文案与配色 ----------------
    readonly property string bannerText: {
        if (!game.started)
            return "等待对手加入…";
        if (status === 1) {
            if (gv.isLocal2P)
                return seatName(winner) + " 获胜";
            if (game.roomRole === 1)
                return winner === game.mySeat ? "你赢了！" : "你输了";
            return seatName(winner) + " 获胜";
        }
        if (gv.isLocal2P)
            return "轮到 " + seatName(turn) + " 走棋";
        if (game.roomRole === 1) {
            return turn === game.mySeat ? "轮到你走棋" : ("等待 " + seatName(turn) + " 走棋");
        }
        return "轮到 " + seatName(turn);
    }
    readonly property string bannerStyle: {
        if (!game.started)
            return "wait";
        if (status === 1) {
            if (gv.isLocal2P)
                return "over";
            if (game.roomRole === 1)
                return winner === game.mySeat ? "win" : "over";
            return "over";
        }
        if (gv.isLocal2P)
            return turn === 0 ? "blue" : "orange";
        if (game.roomRole === 1)
            return turn === game.mySeat ? "mine" : "theirs";
        return "theirs";
    }

    // ---------------- 观察者名字列表 ----------------
    readonly property string observersText: {
        var a = game.observers || [];
        if (a.length === 0)
            return "暂无";
        var s = "";
        for (var i = 0; i < a.length; ++i) {
            if (i > 0)
                s += "、";
            s += a[i];
        }
        return s;
    }

    // ---------------- 玩家信息卡 ----------------
    component PlayerCard: Rectangle {
        id: card
        property int seat: 0
        property string playerName: ""
        property int wallsLeft: 10
        property bool active: false
        property bool isMe: false
        property bool hasPlayer: false

        width: gv.sideW
        height: 74
        radius: 16
        color: active ? "#262219" : "#141d2d"
        border.width: 1
        border.color: active ? Qt.rgba(0.949, 0.706, 0.361, 0.5) : Qt.rgba(1, 1, 1, 0.085)
        Behavior on color {
            ColorAnimation {
                duration: 180
            }
        }
        Behavior on border.color {
            ColorAnimation {
                duration: 180
            }
        }

        // 头像
        Rectangle {
            id: avatar
            x: 14
            anchors.verticalCenter: parent.verticalCenter
            width: 42
            height: 42
            radius: 13
            gradient: Gradient {
                GradientStop {
                    position: 0.0
                    color: card.hasPlayer ? (card.seat === 0 ? "#93c5fd" : "#fdba74") : Qt.rgba(1, 1, 1, 0.07)
                }
                GradientStop {
                    position: 1.0
                    color: card.hasPlayer ? (card.seat === 0 ? "#2563eb" : "#ea580c") : Qt.rgba(1, 1, 1, 0.07)
                }
            }
            Text {
                anchors.centerIn: parent
                text: card.hasPlayer ? (card.playerName.length > 0 ? card.playerName.substring(0, 1) : "?") : "?"
                color: card.hasPlayer ? (card.seat === 0 ? "#06202e" : "#2a1206") : "#8b98ae"
                font.pixelSize: 16
                font.weight: Font.Bold
            }
        }

        Column {
            x: avatar.x + avatar.width + 12
            width: card.width - x - 14
            anchors.verticalCenter: parent.verticalCenter
            spacing: 7

            Row {
                spacing: 6
                Text {
                    text: card.hasPlayer ? (card.playerName.length > 0 ? card.playerName : "—") : "等待加入…"
                    color: card.hasPlayer ? "#e9eef7" : "#617089"
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    width: Math.min(implicitWidth, 170)
                }
                Rectangle {
                    visible: card.isMe
                    width: meText.implicitWidth + 12
                    height: 18
                    radius: 6
                    anchors.verticalCenter: parent.verticalCenter
                    color: Qt.rgba(0.949, 0.706, 0.361, 0.2)
                    border.width: 1
                    border.color: Qt.rgba(0.949, 0.706, 0.361, 0.32)
                    Text {
                        id: meText
                        anchors.centerIn: parent
                        text: "你"
                        color: "#ffd88f"
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                    }
                }
            }

            Item {
                width: parent.width
                height: 12

                Row {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 3
                    Repeater {
                        model: 10
                        Rectangle {
                            required property int index
                            width: 7
                            height: 7
                            radius: 2
                            anchors.verticalCenter: parent.verticalCenter
                            color: index < card.wallsLeft ? (card.seat === 0 ? "#60a5fa" : "#fb923c") : Qt.rgba(1, 1, 1, 0.12)
                        }
                    }
                }
                Text {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: card.wallsLeft + " / 10"
                    color: "#8b98ae"
                    font.pixelSize: 11
                }
            }
        }
    }

    // ---------------- 头部 ----------------
    Item {
        id: head
        x: 0
        y: 0
        width: parent.width
        height: gv.headH

        UiButton {
            id: backBtn
            objectName: "backButton"
            text: gv.isOffline ? "← 退出离线" : "← 离开房间"
            small: true
            anchors.verticalCenter: parent.verticalCenter
            onClicked: gv.isOffline ? game.exitOffline() : game.leaveRoom()
        }

        Row {
            anchors.left: backBtn.right
            anchors.leftMargin: 14
            anchors.right: banner.left
            anchors.rightMargin: 14
            anchors.verticalCenter: parent.verticalCenter
            spacing: 10

            Text {
                text: game.roomName.length > 0 ? game.roomName : "房间"
                color: "#e9eef7"
                font.pixelSize: 16
                font.weight: Font.DemiBold
                elide: Text.ElideRight
                width: Math.min(implicitWidth, 300)
                anchors.verticalCenter: parent.verticalCenter
            }

            // 身份标签（离线双人不显示"你"，显示当前回合的颜色）
            Rectangle {
                width: roleText.implicitWidth + 18
                height: 24
                radius: 12
                anchors.verticalCenter: parent.verticalCenter
                color: gv.isLocal2P ? (gv.turn === 0 ? Qt.rgba(0.376, 0.647, 0.980, 0.16) : Qt.rgba(0.984, 0.573, 0.235, 0.16)) : (game.roomRole === 2 ? Qt.rgba(1, 1, 1, 0.06) : (game.mySeat === 1 ? Qt.rgba(0.984, 0.573, 0.235, 0.16) : Qt.rgba(0.376, 0.647, 0.980, 0.16)))
                border.width: 1
                border.color: gv.isLocal2P ? (gv.turn === 0 ? Qt.rgba(0.376, 0.647, 0.980, 0.4) : Qt.rgba(0.984, 0.573, 0.235, 0.4)) : (game.roomRole === 2 ? "#2a3a52" : (game.mySeat === 1 ? Qt.rgba(0.984, 0.573, 0.235, 0.4) : Qt.rgba(0.376, 0.647, 0.980, 0.4)))
                Text {
                    id: roleText
                    anchors.centerIn: parent
                    text: gv.isLocal2P ? ("双人同屏 · " + (gv.turn === 0 ? "蓝方" : "橙方")) : (gv.isVsAi ? ("人机 · 你是" + (game.mySeat === 0 ? "蓝方" : "橙方")) : (game.roomRole === 2 ? "观战" : ("玩家 · 座位 " + (game.mySeat + 1))))
                    color: gv.isLocal2P ? (gv.turn === 0 ? "#bfdbfe" : "#fed7aa") : (game.roomRole === 2 ? "#b8c4d6" : (game.mySeat === 1 ? "#fed7aa" : "#bfdbfe"))
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                }
            }
        }

        // 回合横幅
        Rectangle {
            id: banner
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            width: bannerLabel.implicitWidth + 34
            height: 34
            radius: 17
            color: gv.bannerStyle === "mine" ? Qt.rgba(0.949, 0.706, 0.361, 0.20) : gv.bannerStyle === "win" ? Qt.rgba(0.176, 0.831, 0.749, 0.16) : gv.bannerStyle === "over" ? Qt.rgba(0.984, 0.443, 0.522, 0.12) : gv.bannerStyle === "wait" ? Qt.rgba(0.949, 0.706, 0.361, 0.10) : gv.bannerStyle === "blue" ? Qt.rgba(0.376, 0.647, 0.980, 0.16) : gv.bannerStyle === "orange" ? Qt.rgba(0.984, 0.573, 0.235, 0.16) : Qt.rgba(1, 1, 1, 0.05)
            border.width: 1
            border.color: gv.bannerStyle === "mine" ? Qt.rgba(0.949, 0.706, 0.361, 0.45) : gv.bannerStyle === "win" ? Qt.rgba(0.176, 0.831, 0.749, 0.40) : gv.bannerStyle === "over" ? Qt.rgba(0.984, 0.443, 0.522, 0.32) : gv.bannerStyle === "wait" ? Qt.rgba(0.949, 0.706, 0.361, 0.25) : gv.bannerStyle === "blue" ? Qt.rgba(0.376, 0.647, 0.980, 0.45) : gv.bannerStyle === "orange" ? Qt.rgba(0.984, 0.573, 0.235, 0.45) : Qt.rgba(1, 1, 1, 0.085)
            Behavior on color {
                ColorAnimation {
                    duration: 160
                }
            }

            Text {
                id: bannerLabel
                anchors.centerIn: parent
                text: gv.bannerText
                color: gv.bannerStyle === "mine" ? "#ffe1ac" : gv.bannerStyle === "win" ? "#99f6e4" : gv.bannerStyle === "over" ? "#fecdd3" : gv.bannerStyle === "wait" ? "#fbd38d" : gv.bannerStyle === "blue" ? "#bfdbfe" : gv.bannerStyle === "orange" ? "#fed7aa" : "#b8c4d6"
                font.pixelSize: 13
                font.weight: Font.DemiBold
            }
        }
    }

    // ---------------- 主体：棋盘 + 侧栏 ----------------
    Item {
        id: body
        objectName: "gameBody"
        anchors.top: head.bottom
        anchors.topMargin: 14
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 4

        // 棋盘卡片
        Rectangle {
            id: boardCard
            x: Math.max(0, (body.width - (gv.cardSize + gv.colGap + gv.sideW)) / 2)
            y: 0
            width: gv.cardSize
            height: gv.cardSize
            radius: 26
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.07)
            gradient: Gradient {
                GradientStop {
                    position: 0.0
                    color: "#1b2638"
                }
                GradientStop {
                    position: 0.6
                    color: "#111a29"
                }
                GradientStop {
                    position: 1.0
                    color: "#0d1422"
                }
            }

            BoardView {
                id: boardView
                objectName: "boardView"
                anchors.fill: parent
                anchors.margins: 8
            }
        }

        // 侧栏
        Column {
            id: side
            objectName: "gameSide"
            x: boardCard.x + boardCard.width + gv.colGap
            y: 0
            width: gv.sideW
            spacing: gv.compactSide ? 7 : 12

            PlayerCard {
                seat: 0
                hasPlayer: game.seat0Name.length > 0
                playerName: game.seat0Name
                wallsLeft: gv.wallsLeft[0]
                active: game.started && gv.status === 0 && gv.turn === 0
                isMe: !gv.isLocal2P && game.roomRole === 1 && game.mySeat === 0
            }

            Text {
                width: gv.sideW
                height: 12
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                text: "VS"
                color: Qt.rgba(1, 1, 1, 0.25)
                font.pixelSize: 10
                font.weight: Font.Bold
                font.letterSpacing: 2
            }

            PlayerCard {
                seat: 1
                hasPlayer: game.seat1Name.length > 0
                playerName: game.seat1Name
                wallsLeft: gv.wallsLeft[1]
                active: game.started && gv.status === 0 && gv.turn === 1
                isMe: !gv.isLocal2P && game.roomRole === 1 && game.mySeat === 1
            }

            // 观战者
            Item {
                visible: !gv.isOffline
                width: gv.sideW
                height: 18
                Text {
                    id: obsLabel
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: "观战者 " + (game.observers ? game.observers.length : 0)
                    color: "#8b98ae"
                    font.pixelSize: 12
                }
                Text {
                    anchors.left: obsLabel.right
                    anchors.leftMargin: 10
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    horizontalAlignment: Text.AlignRight
                    text: gv.observersText
                    color: "#b8c4d6"
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }

            // 人机难度选择（仅离线人机模式显示；切换立即保存到设置）
            Rectangle {
                objectName: "aiLevelRow"
                visible: gv.isVsAi
                width: gv.sideW
                height: gv.isVsAi ? (aiLevelCol.implicitHeight + 16) : 0
                radius: 12
                color: Qt.rgba(1, 1, 1, 0.035)
                border.width: 1
                border.color: Qt.rgba(1, 1, 1, 0.085)
                Column {
                    id: aiLevelCol
                    x: 12
                    y: 8
                    width: parent.width - 24
                    spacing: 6
                    Text {
                        text: "人机难度 · " + game.aiLevelName
                        color: "#8b98ae"
                        font.pixelSize: 12
                    }
                    Row {
                        spacing: 5
                        Repeater {
                            model: ["入门", "普通", "强", "大师"]
                            Rectangle {
                                objectName: "aiLevelBtn" + index
                                width: (gv.sideW - 24 - 15) / 4
                                height: 26
                                radius: 7
                                color: game.aiLevel === index ? "#2f4a72" : "#16202f"
                                border.width: 1
                                border.color: game.aiLevel === index ? "#60a5fa" : "#2a3a52"
                                Text {
                                    anchors.centerIn: parent
                                    text: modelData
                                    color: game.aiLevel === index ? "#bfdbfe" : "#8b98ae"
                                    font.pixelSize: 12
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: game.setAiLevel(index)
                                }
                            }
                        }
                    }
                    Rectangle {
                        visible: game.aiThinking
                        width: parent.width
                        height: visible ? 4 : 0
                        radius: 2
                        color: "#1e2a3d"
                        Rectangle {
                            width: parent.width * game.aiProgress
                            height: parent.height
                            radius: 2
                            color: "#60a5fa"
                        }
                    }
                }
            }

            // 操作提示（随状态着色：普通 / 可行绿蓝 / 不可行红）
            Rectangle {
                id: hintBox
                width: gv.sideW
                height: Math.max(40, hintText.implicitHeight + 20)
                radius: 12
                color: boardView.hintKind === 1 ? Qt.rgba(0.22, 0.741, 0.973, 0.08) : boardView.hintKind === 2 ? Qt.rgba(0.984, 0.443, 0.522, 0.08) : Qt.rgba(1, 1, 1, 0.035)
                border.width: 1
                border.color: boardView.hintKind === 1 ? Qt.rgba(0.22, 0.741, 0.973, 0.35) : boardView.hintKind === 2 ? Qt.rgba(0.984, 0.443, 0.522, 0.35) : Qt.rgba(1, 1, 1, 0.085)
                Behavior on color {
                    ColorAnimation {
                        duration: 120
                    }
                }

                Text {
                    id: hintText
                    x: 13
                    y: 10
                    width: hintBox.width - 26
                    text: boardView.hint
                    color: boardView.hintKind === 1 ? "#bae6fd" : boardView.hintKind === 2 ? "#fecdd3" : "#b8c4d6"
                    font.pixelSize: 13
                    lineHeight: 1.35
                    wrapMode: Text.WordWrap
                }
            }

            // 上一手
            Text {
                width: gv.sideW
                height: 18
                verticalAlignment: Text.AlignVCenter
                leftPadding: 4
                text: game.lastMoveText.length > 0 ? ("上一手 · " + game.lastMoveText) : "尚未落子"
                color: "#8b98ae"
                font.pixelSize: 12
                elide: Text.ElideRight
            }

            // 认输 / 重开
            Row {
                id: actionRow
                width: gv.sideW
                spacing: 10

                UiButton {
                    objectName: "resignButton"
                    width: (actionRow.width - 10) / 2
                    text: "认输"
                    kind: "danger"
                    usable: game.roomRole === 1 && game.started && gv.status === 0
                    onClicked: game.resign()
                }
                UiButton {
                    objectName: "restartButton"
                    width: (actionRow.width - 10) / 2
                    text: "重开"
                    usable: game.roomRole === 1 && game.started
                    onClicked: game.restart()
                }
            }

            // 规则与操作说明（窗口较矮时用精简版，保证侧栏完整可见）
            Text {
                width: gv.sideW
                text: gv.rulesText
                color: "#75839a"
                font.pixelSize: 12
                lineHeight: 1.5
                wrapMode: Text.WordWrap
            }
        }
    }
}
