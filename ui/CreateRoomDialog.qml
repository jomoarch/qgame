import QtQuick

// 创建房间弹窗：可填写自定义房间名；留空则使用默认名称 <我的名称>的房间。
Item {
    id: dlg
    objectName: "createRoomDialog"
    visible: false
    signal closed

    property string errorText: ""

    function open() {
        roomInput.text = "";
        errorText = "";
        visible = true;
        Qt.callLater(function () {
            roomInput.forceActiveFocus();
        });
    }
    function close() {
        visible = false;
        closed();
    }
    function submit() {
        if (!game.connected) {
            errorText = "尚未连接服务器";
            return;
        }
        if (game.inRoom) {
            errorText = "当前已在房间中";
            return;
        }
        game.createRoom(roomInput.text);
        errorText = "";
        visible = false;
        closed();
    }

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
        }

        Column {
            id: col
            x: 24
            y: 24
            width: parent.width - 48
            spacing: 12

            Text {
                width: parent.width
                text: "创建房间"
                color: "#e9eef7"
                font.pixelSize: 17
                font.weight: Font.DemiBold
            }
            Text {
                width: parent.width
                text: "填写房间名称（最多 16 个字符）；留空将使用默认名称「" + game.defaultRoomName + "」"
                color: "#8b98ae"
                font.pixelSize: 12
                lineHeight: 1.35
                wrapMode: Text.WordWrap
            }

            Rectangle {
                width: parent.width
                height: 42
                radius: 10
                color: "#0e1726"
                border.width: 1
                border.color: roomInput.activeFocus ? "#f2b45c" : "#2a3a52"
                Behavior on border.color {
                    ColorAnimation {
                        duration: 120
                    }
                }

                Text {
                    id: roomPlaceholder
                    objectName: "roomNamePlaceholder"
                    anchors.left: parent.left
                    anchors.leftMargin: 13
                    anchors.verticalCenter: parent.verticalCenter
                    visible: roomInput.text.length === 0
                    text: game.defaultRoomName
                    color: "#55637a"
                    font.pixelSize: 13
                }
                TextInput {
                    id: roomInput
                    objectName: "roomNameInput"
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    maximumLength: 16
                    verticalAlignment: TextInput.AlignVCenter
                    color: "#e9eef7"
                    font.pixelSize: 13
                    selectionColor: "#3b82f6"
                    selectedTextColor: "#ffffff"
                    selectByMouse: true
                    clip: true
                    onAccepted: dlg.submit()
                    Keys.onEscapePressed: dlg.close()
                }
            }

            Text {
                visible: dlg.errorText.length > 0
                width: parent.width
                text: dlg.errorText
                color: "#fda4af"
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }

            Item {
                width: parent.width
                height: 40

                Row {
                    anchors.right: parent.right
                    spacing: 10

                    UiButton {
                        text: "取消"
                        kind: "ghost"
                        onClicked: dlg.close()
                    }
                    UiButton {
                        objectName: "createRoomConfirmBtn"
                        text: "创建房间"
                        kind: "primary"
                        onClicked: dlg.submit()
                    }
                }
            }

            Text {
                width: parent.width
                text: "房间编号由服务器自动分配；创建后可在房间界面等待对手加入或观战。"
                color: "#5f6d82"
                font.pixelSize: 11
                lineHeight: 1.35
                wrapMode: Text.WordWrap
            }
        }
    }
}
