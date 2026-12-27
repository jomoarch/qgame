import QtQuick

// 房间界面（大厅）：竖着排列服务器上的房间，点按钮加入对局 / 观战
Item {
    id: view
    signal createRoomRequested()

    // 头部：标题 + 说明 + 刷新 / 创建
    Item {
        id: header
        anchors.top: parent.top
        anchors.topMargin: 6
        anchors.left: parent.left
        anchors.leftMargin: 28
        anchors.right: parent.right
        anchors.rightMargin: 28
        height: 62

        Text {
            id: title
            text: "大厅"
            color: "#e9eef7"
            font.pixelSize: 26
            font.weight: Font.DemiBold
        }
        Text {
            anchors.left: parent.left
            anchors.top: title.bottom
            anchors.topMargin: 5
            text: game.connected ? "选择房间加入对局或观战" : (game.connecting ? "正在连接服务器…" : (game.hasServer ? "未连接 · 请检查服务器地址，或点右侧「重连」" : "尚未设置服务器地址，请点击右上角设置"))
            color: "#8b98ae"
            font.pixelSize: 13
        }

        Row {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            spacing: 10
            UiButton {
                text: game.connected ? "刷新" : "重连"
                usable: !game.connecting
                onClicked: {
                    if (game.connected)
                        game.refreshRooms();
                    else
                        game.reconnect();
                }
            }
            UiButton {
                objectName: "createRoomBtn"
                text: "＋ 创建房间"
                kind: "primary"
                usable: game.connected
                onClicked: view.createRoomRequested()
            }
        }
    }

    // 房间列表
    ListView {
        id: roomList
        anchors.top: header.bottom
        anchors.topMargin: 14
        anchors.left: parent.left
        anchors.leftMargin: 28
        anchors.right: parent.right
        anchors.rightMargin: 28
        anchors.bottom: footer.top
        anchors.bottomMargin: 8
        spacing: 12
        clip: true
        model: game.rooms
        boundsBehavior: Flickable.StopAtBounds

        delegate: Rectangle {
            id: card
            required property var modelData
            width: roomList.width
            height: 84
            radius: 18
            color: cardHover.hovered ? "#18233a" : "#131c2c"
            border.width: 1
            border.color: cardHover.hovered ? "#5a4a2f" : "#222e42"
            Behavior on color {
                ColorAnimation {
                    duration: 120
                }
            }

            HoverHandler {
                id: cardHover
            }

            // 房间图标
            Rectangle {
                width: 46
                height: 46
                radius: 14
                x: 18
                anchors.verticalCenter: parent.verticalCenter
                color: Qt.rgba(0.949, 0.706, 0.361, 0.13)
                border.width: 1
                border.color: Qt.rgba(0.949, 0.706, 0.361, 0.22)
                Canvas {
                    anchors.centerIn: parent
                    width: 24
                    height: 24
                    onPaint: {
                        var c = getContext("2d");
                        c.reset();
                        c.strokeStyle = "#f2b45c";
                        c.lineWidth = 1.8;
                        c.lineCap = "round";
                        c.lineJoin = "round";
                        c.beginPath();
                        c.rect(3.5, 3.5, 17, 17);
                        c.moveTo(12, 3.5);
                        c.lineTo(12, 11);
                        c.moveTo(12, 15);
                        c.lineTo(12, 20.5);
                        c.moveTo(3.5, 12);
                        c.lineTo(9, 12);
                        c.moveTo(15, 12);
                        c.lineTo(20.5, 12);
                        c.stroke();
                    }
                }
            }

            // 房间名 + 成员信息
            Column {
                anchors.left: parent.left
                anchors.leftMargin: 80
                anchors.right: actions.left
                anchors.rightMargin: 16
                anchors.verticalCenter: parent.verticalCenter
                spacing: 7

                // 房间名 + 右侧较浅颜色的房间编号
                Item {
                    width: parent.width
                    height: roomNameText.implicitHeight

                    Text {
                        id: roomNameText
                        width: Math.min(implicitWidth, parent.width - roomIdLabel.width - 8)
                        text: card.modelData.name
                        color: "#e9eef7"
                        font.pixelSize: 16
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Text {
                        id: roomIdLabel
                        objectName: "roomIdLabel"
                        anchors.left: roomNameText.right
                        anchors.leftMargin: 8
                        anchors.verticalCenter: roomNameText.verticalCenter
                        text: "#" + card.modelData.id
                        color: "#75849b"
                        font.pixelSize: 12
                        font.weight: Font.Medium
                    }
                }
                Row {
                    spacing: 7
                    Text {
                        text: card.modelData.p0.length > 0 ? card.modelData.p0 : "空位"
                        color: card.modelData.p0.length > 0 ? "#c7d2e2" : "#617089"
                        font.pixelSize: 13
                    }
                    Text {
                        text: "VS"
                        color: "#48566e"
                        font.pixelSize: 10
                        font.weight: Font.Bold
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        text: card.modelData.p1.length > 0 ? card.modelData.p1 : "空位"
                        color: card.modelData.p1.length > 0 ? "#c7d2e2" : "#617089"
                        font.pixelSize: 13
                    }
                    Text {
                        text: "·"
                        color: "#48566e"
                        font.pixelSize: 13
                    }
                    Text {
                        text: card.modelData.observers + " 人观战"
                        color: "#8b98ae"
                        font.pixelSize: 13
                    }
                }
            }

            // 状态 + 按钮
            Row {
                id: actions
                anchors.right: parent.right
                anchors.rightMargin: 18
                anchors.verticalCenter: parent.verticalCenter
                spacing: 10

                Rectangle {
                    width: statusRow.width + 20
                    height: 24
                    radius: 12
                    anchors.verticalCenter: parent.verticalCenter
                    color: card.modelData.playing ? Qt.rgba(0.176, 0.831, 0.749, 0.12) : Qt.rgba(0.949, 0.706, 0.361, 0.12)
                    border.width: 1
                    border.color: card.modelData.playing ? Qt.rgba(0.176, 0.831, 0.749, 0.28) : Qt.rgba(0.949, 0.706, 0.361, 0.28)
                    Row {
                        id: statusRow
                        anchors.centerIn: parent
                        spacing: 6
                        Rectangle {
                            visible: card.modelData.playing
                            width: 6
                            height: 6
                            radius: 3
                            color: "#2dd4bf"
                            anchors.verticalCenter: parent.verticalCenter
                            SequentialAnimation on opacity {
                                loops: Animation.Infinite
                                NumberAnimation {
                                    from: 1.0
                                    to: 0.4
                                    duration: 800
                                    easing.type: Easing.InOutQuad
                                }
                                NumberAnimation {
                                    from: 0.4
                                    to: 1.0
                                    duration: 800
                                    easing.type: Easing.InOutQuad
                                }
                            }
                        }
                        Text {
                            text: card.modelData.playing ? "对局中" : "等待对手"
                            color: card.modelData.playing ? "#5eead4" : "#fbd38d"
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                        }
                    }
                }
                UiButton {
                    text: "加入对局"
                    kind: "primary"
                    small: true
                    visible: card.modelData.canJoin
                    usable: game.connected
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: game.joinRoom(card.modelData.id, false)
                }
                UiButton {
                    objectName: "lobbyWatchBtn"
                    text: "观战"
                    small: true
                    usable: game.connected
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: game.joinRoom(card.modelData.id, true)
                }
            }
        }
    }

    // 空列表提示
    Rectangle {
        visible: game.rooms.length === 0
        anchors.top: roomList.top
        anchors.left: roomList.left
        anchors.right: roomList.right
        height: 150
        radius: 18
        color: "transparent"
        border.width: 1
        border.color: "#222e42"
        Text {
            anchors.centerIn: parent
            width: parent.width - 40
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: game.connected ? "暂时没有房间，点击右上角「创建房间」开一局吧" : (game.connecting ? "正在获取房间列表…" : "连接到服务器后，这里会显示房间列表")
            color: "#75839a"
            font.pixelSize: 14
        }
    }

    // 底部统计
    Item {
        id: footer
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 16
        width: parent.width
        height: 20
        Text {
            anchors.centerIn: parent
            text: "共 " + game.rooms.length + " 个房间 · 观战者只能查看棋盘，不能操作"
            color: "#75839a"
            font.pixelSize: 13
        }
    }
}
