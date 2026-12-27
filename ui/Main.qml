import QtQuick

// 主窗口：左上角显示自己的名称与连接状态，右上角是离线对战切换按钮与设置按钮。
// 未进入对局时显示大厅（房间列表），加入房间或进入离线模式后显示对局界面。
Window {
    id: win
    width: 1240
    height: 820
    // 可自由拖拽 / 最大化，尺寸限制在 [最小, 最大] 范围内；内部布局随窗口自适应。
    minimumWidth: 860
    minimumHeight: 680
    maximumWidth: 3840
    maximumHeight: 2160
    visible: true
    title: game.offlineKind !== 0 ? "墙棋 Quoridor · 离线对战" : "墙棋 Quoridor · 局域网对战"
    color: "#0a0f17"

    // 背景
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop {
                position: 0.0
                color: "#0c1422"
            }
            GradientStop {
                position: 1.0
                color: "#070b12"
            }
        }
    }
    Rectangle {
        width: 600
        height: 600
        radius: 300
        x: parent.width - 400
        y: -320
        color: Qt.rgba(0.949, 0.706, 0.361, 0.07)
        antialiasing: true
    }
    Rectangle {
        width: 520
        height: 520
        radius: 260
        x: -240
        y: parent.height - 280
        color: Qt.rgba(0.22, 0.741, 0.973, 0.05)
        antialiasing: true
    }

    Item {
        id: root
        anchors.fill: parent
        anchors.leftMargin: 28
        anchors.rightMargin: 28
        anchors.topMargin: 18
        anchors.bottomMargin: 18

        // ---------------- 顶栏 ----------------
        Item {
            id: topBar
            width: parent.width
            height: 56

            // 自己的名称（最左）
            Rectangle {
                id: meAvatar
                anchors.verticalCenter: parent.verticalCenter
                width: 42
                height: 42
                radius: 13
                gradient: Gradient {
                    GradientStop {
                        position: 0.0
                        color: "#ffe2a8"
                    }
                    GradientStop {
                        position: 1.0
                        color: "#e59f45"
                    }
                }
                Text {
                    anchors.centerIn: parent
                    text: game.myName.length > 0 ? game.myName.substring(0, 1) : "?"
                    color: "#241405"
                    font.pixelSize: 17
                    font.weight: Font.Bold
                }
            }

            Column {
                anchors.left: meAvatar.right
                anchors.leftMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                spacing: 3

                Text {
                    text: game.myName
                    color: "#e9eef7"
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                }
                Row {
                    spacing: 6
                    Rectangle {
                        id: statusDot
                        width: 7
                        height: 7
                        radius: 4
                        anchors.verticalCenter: parent.verticalCenter
                        color: game.offlineKind !== 0 ? "#a78bfa" : game.connected ? "#34d399" : game.connecting ? "#f2b45c" : "#64748b"
                        NumberAnimation on opacity {
                            running: game.connecting
                            loops: Animation.Infinite
                            from: 1.0
                            to: 0.25
                            duration: 650
                            easing.type: Easing.InOutQuad
                            onRunningChanged: if (!running)
                                statusDot.opacity = 1.0
                        }
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: game.offlineKind !== 0 ? (game.roomName.length > 0 ? game.roomName : "离线模式") : game.connected ? ("已连接 · " + game.server) : game.connecting ? ("正在连接 " + game.server + "…") : (game.hasServer ? ("未连接 · " + game.server) : "尚未设置服务器")
                        color: "#8b98ae"
                        font.pixelSize: 12
                    }
                }
            }

            // 离线对战切换按钮（设置按钮左侧）
            Rectangle {
                id: offlineBtn
                objectName: "offlineButton"
                anchors.right: settingsBtn.left
                anchors.rightMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                width: offlineLabel.implicitWidth + 30
                height: 42
                radius: 13
                z: 121
                color: offlineMenu.visible || game.offlineKind !== 0 ? "#263349" : (offHover.hovered ? "#1f2c42" : "#131c2c")
                border.width: 1
                border.color: offlineMenu.visible || game.offlineKind !== 0 ? Qt.rgba(0.654, 0.545, 0.980, 0.45) : Qt.rgba(1, 1, 1, 0.085)
                Behavior on color {
                    ColorAnimation {
                        duration: 120
                    }
                }

                HoverHandler {
                    id: offHover
                }

                Text {
                    id: offlineLabel
                    anchors.centerIn: parent
                    text: game.offlineKind === 2 ? "离线 · 人机" : game.offlineKind === 1 ? "离线 · 双人" : "离线对战"
                    color: game.offlineKind !== 0 ? "#ddd6fe" : "#d7dfeb"
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                }
                MouseArea {
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: offlineMenu.visible = !offlineMenu.visible
                }
            }

            // 设置按钮（最右）
            Rectangle {
                id: settingsBtn
                objectName: "settingsButton"
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                width: 42
                height: 42
                radius: 13
                color: setHover.hovered ? "#1f2c42" : "#131c2c"
                border.width: 1
                border.color: setHover.hovered ? Qt.rgba(0.949, 0.706, 0.361, 0.35) : Qt.rgba(1, 1, 1, 0.085)
                Behavior on color {
                    ColorAnimation {
                        duration: 120
                    }
                }

                HoverHandler {
                    id: setHover
                }

                Canvas {
                    id: gearCanvas
                    anchors.centerIn: parent
                    width: 22
                    height: 22
                    onPaint: {
                        var c = getContext("2d");
                        c.reset();
                        c.strokeStyle = setHover.hovered ? "#ffd88f" : "#cbd5e1";
                        c.lineWidth = 1.9;
                        c.lineCap = "round";
                        for (var i = 0; i < 8; ++i) {
                            var a = i * Math.PI / 4;
                            c.beginPath();
                            c.moveTo(11 + Math.cos(a) * 6.2, 11 + Math.sin(a) * 6.2);
                            c.lineTo(11 + Math.cos(a) * 9.4, 11 + Math.sin(a) * 9.4);
                            c.stroke();
                        }
                        c.beginPath();
                        c.arc(11, 11, 5.6, 0, Math.PI * 2);
                        c.stroke();
                        c.beginPath();
                        c.arc(11, 11, 1.6, 0, Math.PI * 2);
                        c.stroke();
                    }
                }
                Connections {
                    target: setHover
                    function onHoveredChanged() {
                        gearCanvas.requestPaint();
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: settingsDlg.open(game.server, game.myName)
                }
            }
        }

        // ---------------- 内容区：大厅 / 对局 ----------------
        Item {
            id: content
            anchors.top: topBar.bottom
            anchors.topMargin: 8
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom

            LobbyView {
                id: lobbyView
                anchors.fill: parent
                visible: !game.inGame
                onCreateRoomRequested: createRoomDlg.open()
            }

            GameView {
                id: gameView
                anchors.fill: parent
                visible: game.inGame
                onVisibleChanged: if (visible)
                    Qt.callLater(gameView.activateFocus)
            }
        }

        // ---------------- 离线模式菜单 ----------------
        Rectangle {
            id: offlineMenu
            objectName: "offlineMenu"
            z: 120
            visible: false
            x: offlineBtn.x + offlineBtn.width - width
            y: offlineBtn.y + offlineBtn.height + 8
            width: 224
            height: game.offlineKind !== 0 ? 144 : 100
            radius: 14
            color: "#131d2e"
            border.width: 1
            border.color: "#2c3b54"

            Column {
                anchors.fill: parent
                anchors.margins: 8
                spacing: 4

                UiButton {
                    objectName: "offlineTwoPlayerBtn"
                    width: parent.width
                    text: "双人同屏"
                    kind: "chipOn"
                    onClicked: {
                        offlineMenu.visible = false;
                        game.startOffline(1);
                    }
                }
                UiButton {
                    objectName: "offlineAiBtn"
                    width: parent.width
                    text: "人机对战"
                    kind: "chipOn"
                    onClicked: {
                        offlineMenu.visible = false;
                        game.startOffline(2);
                    }
                }
                UiButton {
                    objectName: "offlineExitBtn"
                    visible: game.offlineKind !== 0
                    width: parent.width
                    text: "退出离线 · 返回大厅"
                    kind: "chipOff"
                    onClicked: {
                        offlineMenu.visible = false;
                        game.exitOffline();
                    }
                }
            }
        }

        // ---------------- 创建房间弹窗 ----------------
        CreateRoomDialog {
            id: createRoomDlg
            anchors.fill: parent
            z: 110
            onClosed: {
                if (game.inGame)
                    gameView.activateFocus();
            }
        }

        // ---------------- 设置弹窗 ----------------
        SettingsDialog {
            id: settingsDlg
            anchors.fill: parent
            z: 100
            onClosed: {
                if (game.inGame)
                    gameView.activateFocus();
            }
        }

        // ---------------- 轻提示 ----------------
        Rectangle {
            id: toastBox
            z: 200
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 24
            width: Math.min(root.width - 80, toastLabel.implicitWidth + 40)
            height: 38
            radius: 19
            color: "#f2152032"
            border.width: 1
            border.color: "#3a4a63"
            opacity: 0
            visible: opacity > 0
            Behavior on opacity {
                NumberAnimation {
                    duration: 180
                }
            }

            Text {
                id: toastLabel
                anchors.centerIn: parent
                color: "#e9eef7"
                font.pixelSize: 13
                elide: Text.ElideRight
                width: Math.min(implicitWidth, root.width - 120)
            }
        }
        Timer {
            id: toastTimer
            interval: 2400
            onTriggered: toastBox.opacity = 0
        }
        Connections {
            target: game
            function onToast(text) {
                toastLabel.text = text;
                toastBox.opacity = 1;
                toastTimer.restart();
            }
        }
    }
}
