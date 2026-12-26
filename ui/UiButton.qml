import QtQuick

// 统一样式的按钮：primary(琥珀) / ghost(玻璃) / danger(红) / chipOn / chipOff
Rectangle {
    id: btn
    property string text: ""
    property string kind: "ghost"
    property bool small: false
    property bool usable: true
    signal clicked

    readonly property color textColor: {
        if (btn.kind === "primary")
            return "#241405";
        if (btn.kind === "danger")
            return "#fda4af";
        if (btn.kind === "chipOn")
            return "#ffe1ac";
        if (btn.kind === "chipOff")
            return "#8b98ae";
        return "#d7dfeb";
    }

    implicitWidth: label.implicitWidth + (small ? 26 : 38)
    implicitHeight: small ? 32 : 40
    radius: small ? 9 : 11
    opacity: usable ? 1.0 : 0.38
    scale: ma.pressed ? 0.97 : 1.0
    Behavior on scale {
        NumberAnimation {
            duration: 80
        }
    }

    Gradient {
        id: primaryGrad
        GradientStop {
            position: 0.0
            color: hov.hovered ? "#ffe2a8" : "#ffd58a"
        }
        GradientStop {
            position: 1.0
            color: hov.hovered ? "#f0b062" : "#e59f45"
        }
    }
    gradient: kind === "primary" ? primaryGrad : null

    color: {
        if (kind === "primary")
            return "#f2b45c";
        if (kind === "danger")
            return hov.hovered ? "#3a1d28" : "#2a1820";
        if (kind === "chipOn")
            return hov.hovered ? "#2e3a4f" : "#263349";
        if (kind === "chipOff")
            return hov.hovered ? "#1a2537" : "#131c2b";
        return hov.hovered ? "#222e42" : "#1a2436";
    }
    border.width: 1
    border.color: {
        if (kind === "primary")
            return "#ffd58a";
        if (kind === "danger")
            return hov.hovered ? "#7a3a49" : "#542a35";
        if (kind === "chipOn")
            return "#8c6a3c";
        if (kind === "chipOff")
            return "#263248";
        return hov.hovered ? "#3a4a63" : "#2a3a52";
    }
    Behavior on color {
        ColorAnimation {
            duration: 120
        }
    }

    HoverHandler {
        id: hov
        enabled: btn.usable
    }

    Text {
        id: label
        anchors.centerIn: parent
        text: btn.text
        color: btn.textColor
        font.pixelSize: btn.small ? 13 : 14
        font.weight: Font.DemiBold
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: btn.usable ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: if (btn.usable)
            btn.clicked()
    }
}
