import QtQuick

// 设置弹窗：服务器地址 + 我的名称（保存在 exe 同目录 qgame_settings.ini）
Item {
    id: dlg
    objectName: "settingsDialog"
    visible: false
    signal closed

    function open(server, name) {
        closeHistory();
        serverInput.text = server || "";
        nameInput.text = name || "";
        errorText = "";
        visible = true;
        Qt.callLater(function () {
            serverInput.forceActiveFocus();
            serverInput.selectAll();
        });
    }
    function close() {
        closeHistory();
        visible = false;
        closed();
    }
    function submit() {
        var err = game.applySettings(serverInput.text, nameInput.text);
        if (err && err.length > 0) {
            errorText = err;
            return;
        }
        errorText = "";
        closeHistory();
        visible = false;
        closed();
    }
    function openHistory() {
        if (game.serverHistory.length > 0)
            historyOpen = true;
    }
    function closeHistory() {
        historyOpen = false;
    }
    function toggleHistory() {
        historyOpen = !historyOpen && game.serverHistory.length > 0;
    }

    property string errorText: ""
    property bool historyOpen: false

    // 背景遮罩
    Rectangle {
        anchors.fill: parent
        color: "#b803060b"
        MouseArea {
            anchors.fill: parent
            onClicked: dlg.close()
        }
    }

    // 柔和阴影
    Rectangle {
        x: panel.x - 10
        y: panel.y + 6
        width: panel.width + 20
        height: panel.height + 18
        radius: 30
        color: "#55000000"
    }

    Rectangle {
        id: panel
        width: 430
        height: col.implicitHeight + 48
        anchors.centerIn: parent
        radius: 22
        border.width: 1
        border.color: "#2f3d55"
        gradient: Gradient {
            GradientStop {
                position: 0.0
                color: "#192435"
            }
            GradientStop {
                position: 1.0
                color: "#101827"
            }
        }
        MouseArea {
            anchors.fill: parent
            onClicked: dlg.closeHistory()
        }  // 吞掉点击，避免点内容时关掉弹窗

        Column {
            id: col
            x: 24
            y: 22
            width: parent.width - 48
            spacing: 0

            // 标题栏
            Item {
                width: parent.width
                height: 34
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "设置"
                    color: "#e9eef7"
                    font.pixelSize: 18
                    font.weight: Font.DemiBold
                }
                Item {
                    width: 32
                    height: 32
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    Rectangle {
                        anchors.fill: parent
                        radius: 10
                        color: closeHover.hovered ? "#243149" : "#16202f"
                        border.width: 1
                        border.color: "#2a3a52"
                    }
                    Canvas {
                        anchors.centerIn: parent
                        width: 14
                        height: 14
                        onPaint: {
                            var c = getContext("2d");
                            c.reset();
                            c.strokeStyle = "#b8c4d6";
                            c.lineWidth = 1.8;
                            c.lineCap = "round";
                            c.beginPath();
                            c.moveTo(2, 2);
                            c.lineTo(12, 12);
                            c.moveTo(12, 2);
                            c.lineTo(2, 12);
                            c.stroke();
                        }
                    }
                    HoverHandler {
                        id: closeHover
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: dlg.close()
                    }
                }
            }

            Item {
                width: 1
                height: 14
            }

            // 服务器地址
            Text {
                text: "服务器地址"
                color: "#8b98ae"
                font.pixelSize: 13
            }
            Item {
                width: 1
                height: 7
            }
            Rectangle {
                id: serverField
                width: parent.width
                height: 42
                radius: 11
                color: "#0b1220"
                border.width: 1
                border.color: serverInput.activeFocus || dlg.historyOpen ? "#b38f55" : "#2a3a52"
                Behavior on border.color {
                    ColorAnimation {
                        duration: 120
                    }
                }
                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 13
                    anchors.verticalCenter: parent.verticalCenter
                    visible: serverInput.text.length === 0
                    text: "例如 192.168.1.20:9000"
                    color: "#55637a"
                    font.pixelSize: 14
                }
                TextInput {
                    id: serverInput
                    objectName: "serverInput"
                    anchors.fill: parent
                    anchors.leftMargin: 13
                    anchors.rightMargin: 46
                    verticalAlignment: TextInput.AlignVCenter
                    color: "#e9eef7"
                    selectionColor: "#3b5a86"
                    selectedTextColor: "#ffffff"
                    font.pixelSize: 14
                    selectByMouse: true
                    clip: true
                    Keys.onReturnPressed: dlg.submit()
                    Keys.onEnterPressed: dlg.submit()
                    Keys.onEscapePressed: dlg.historyOpen ? dlg.closeHistory() : dlg.close()
                    Keys.onDownPressed: dlg.openHistory()
                    Keys.onTabPressed: nameInput.forceActiveFocus()
                }
                // 右侧下拉小三角
                Item {
                    id: historyArrow
                    objectName: "serverHistoryBtn"
                    width: 36
                    height: parent.height
                    anchors.right: parent.right
                    anchors.rightMargin: 3
                    HoverHandler {
                        id: arrowHover
                        onHoveredChanged: arrowCanvas.requestPaint()
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: dlg.toggleHistory()
                    }
                    Canvas {
                        id: arrowCanvas
                        anchors.centerIn: parent
                        width: 12
                        height: 8
                        rotation: dlg.historyOpen ? 180 : 0
                        Behavior on rotation {
                            NumberAnimation {
                                duration: 140
                            }
                        }
                        onPaint: {
                            var c = getContext("2d");
                            c.reset();
                            c.fillStyle = (arrowHover.hovered || dlg.historyOpen) ? "#e9eef7" : "#8b98ae";
                            c.beginPath();
                            c.moveTo(1, 2);
                            c.lineTo(11, 2);
                            c.lineTo(6, 7);
                            c.closePath();
                            c.fill();
                        }
                    }
                }
            }
            Item {
                width: 1
                height: 6
            }
            Text {
                text: "修改后将立即重连、刷新房间列表并更新地址缓存"
                color: "#74829a"
                font.pixelSize: 12
            }

            Item {
                width: 1
                height: 16
            }

            // 我的名称
            Text {
                text: "我的名称"
                color: "#8b98ae"
                font.pixelSize: 13
            }
            Item {
                width: 1
                height: 7
            }
            Rectangle {
                width: parent.width
                height: 42
                radius: 11
                color: "#0b1220"
                border.width: 1
                border.color: nameInput.activeFocus ? "#b38f55" : "#2a3a52"
                Behavior on border.color {
                    ColorAnimation {
                        duration: 120
                    }
                }
                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 13
                    anchors.verticalCenter: parent.verticalCenter
                    visible: nameInput.text.length === 0
                    text: "最多 12 个字符"
                    color: "#55637a"
                    font.pixelSize: 14
                }
                TextInput {
                    id: nameInput
                    objectName: "nameInput"
                    anchors.fill: parent
                    anchors.leftMargin: 13
                    anchors.rightMargin: 13
                    verticalAlignment: TextInput.AlignVCenter
                    color: "#e9eef7"
                    selectionColor: "#3b5a86"
                    selectedTextColor: "#ffffff"
                    font.pixelSize: 14
                    selectByMouse: true
                    clip: true
                    maximumLength: 12
                    Keys.onReturnPressed: dlg.submit()
                    Keys.onEnterPressed: dlg.submit()
                    Keys.onEscapePressed: dlg.close()
                }
            }
            Item {
                width: 1
                height: 6
            }
            Text {
                text: "修改后立即更新（顶栏与所在房间同步生效，无需重连）"
                color: "#74829a"
                font.pixelSize: 12
            }

            Item {
                width: 1
                height: errorText.length > 0 ? 12 : 0
            }
            Text {
                visible: errorText.length > 0
                width: parent.width
                text: dlg.errorText
                color: "#fda4af"
                font.pixelSize: 13
                wrapMode: Text.WordWrap
            }
            Item {
                width: 1
                height: 12
            }

            Row {
                anchors.right: parent.right
                spacing: 10
                UiButton {
                    text: "取消"
                    onClicked: dlg.close()
                }
                UiButton {
                    text: "保存"
                    kind: "primary"
                    onClicked: dlg.submit()
                }
            }

            Item {
                width: 1
                height: 14
            }
            Rectangle {
                width: parent.width
                height: 1
                color: "#1c2739"
            }
            Item {
                width: 1
                height: 10
            }
            Text {
                width: parent.width
                text: "设置文件：" + game.settingsPath
                color: "#64748b"
                font.pixelSize: 11
                elide: Text.ElideMiddle
            }
        }

        // 历史地址下拉：按上次使用时间倒序（最新在前，去重）
        Rectangle {
            id: historyPopup
            objectName: "serverHistoryPopup"
            visible: dlg.historyOpen && game.serverHistory.length > 0
            z: 20
            x: col.x + serverField.x
            y: col.y + serverField.y + serverField.height + 6
            width: serverField.width
            height: Math.min(game.serverHistory.length * 38 + 8, 194)
            radius: 11
            color: "#0e1726"
            border.width: 1
            border.color: "#3a4a63"
            clip: true
            ListView {
                anchors.fill: parent
                anchors.margins: 4
                model: game.serverHistory
                clip: true
                delegate: Item {
                    objectName: "serverHistoryItem"
                    width: parent.width
                    height: 34
                    Rectangle {
                        anchors.fill: parent
                        radius: 7
                        color: itemHover.hovered ? "#243349" : (modelData === serverInput.text.trim() ? "#1b2a40" : "transparent")
                    }
                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - 60
                        text: modelData
                        color: "#e9eef7"
                        font.pixelSize: 13
                        elide: Text.ElideMiddle
                    }
                    Text {
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        visible: modelData === game.server
                        text: "默认"
                        color: "#e2b46c"
                        font.pixelSize: 11
                    }
                    HoverHandler {
                        id: itemHover
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            serverInput.text = modelData;
                            dlg.closeHistory();
                        }
                    }
                }
            }
        }
    }
}
