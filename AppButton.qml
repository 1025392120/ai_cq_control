import QtQuick 2.15
import QtQuick.Controls 2.15

Button {
    id: control
    property bool primary: false
    property bool destructive: false
    implicitWidth: Math.max(112, contentItem.implicitWidth + 32)
    implicitHeight: 34
    padding: 8
    horizontalPadding: 16
    hoverEnabled: true
    font.family: "Microsoft YaHei UI"
    font.pixelSize: 13
    font.weight: Font.DemiBold
    contentItem: Text {
        text: control.text
        font: control.font
        color: !control.enabled ? "#9AAEB5" : control.primary ? "#FFFFFF"
            : control.destructive ? "#B84B59" : "#167C82"
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        radius: 8
        color: !control.enabled ? "#EDF2F4" : control.down ? (control.primary ? "#087E84" : "#CDEAE9")
            : control.primary ? (control.hovered ? "#0CA5AB" : "#109499")
            : control.destructive ? (control.hovered ? "#FBE4E7" : "#FFF3F4")
            : (control.hovered ? "#DDF2F0" : "#EFF8F7")
        border.width: control.visualFocus ? 2 : 1
        border.color: control.visualFocus ? "#0B989F" : control.primary ? "transparent"
            : control.destructive ? "#F1D4D9" : "#CEE6E5"
        Behavior on color { ColorAnimation { duration: 120 } }
    }
}
