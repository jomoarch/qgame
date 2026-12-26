import QtQuick

// 一枚棋子：座位 0 为蓝色，座位 1 为橙色；当前行动方的棋子带一圈光环。
// 位置由父级（BoardView）绑定到平滑动画坐标，本组件只负责外观。
Item {
    id: root

    property real diameter: 40
    property bool seatOne: false
    property bool active: false    // 轮到这一方走棋
    property bool moving: false    // 正沿"对方中转"两段动画移动时抬到上层

    width: diameter
    height: diameter

    // 当前回合一圈细光环
    Rectangle {
        visible: root.active
        anchors.centerIn: parent
        width: root.diameter + 9
        height: width
        radius: width / 2
        color: "transparent"
        border.width: 2
        border.color: root.seatOne ? Qt.rgba(0.984, 0.573, 0.235, 0.9) : Qt.rgba(0.376, 0.647, 0.980, 0.9)
    }

    // 球体：纵向渐变模拟球面
    Rectangle {
        anchors.fill: parent
        radius: width / 2
        gradient: Gradient {
            GradientStop {
                position: 0.0
                color: root.seatOne ? "#fed7aa" : "#bfdbfe"
            }
            GradientStop {
                position: 0.55
                color: root.seatOne ? "#fb923c" : "#60a5fa"
            }
            GradientStop {
                position: 1.0
                color: root.seatOne ? "#c2410c" : "#1d4ed8"
            }
        }
        border.width: 1
        border.color: Qt.rgba(1, 1, 1, 0.28)
    }

    // 高光
    Rectangle {
        width: root.diameter * 0.34
        height: root.diameter * 0.17
        radius: height / 2
        x: root.diameter * 0.16
        y: root.diameter * 0.14
        rotation: -30
        color: Qt.rgba(1, 1, 1, 0.5)
    }
}
