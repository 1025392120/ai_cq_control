import QtQuick 2.15
import QtQuick.Controls 2.15

TextField {
    id: control
    implicitHeight: 34
    padding: 8
    leftPadding: 12
    rightPadding: 12
    font.family: "Microsoft YaHei UI"
    font.pixelSize: 12
    color: "#324F5C"
    placeholderTextColor: "#9AAEB7"
    selectionColor: "#BDEAE5"
    selectedTextColor: "#153D45"
    hoverEnabled: true
    background: Rectangle {
        radius: 7
        color: control.enabled ? "#FFFFFF" : "#F1F5F6"
        border.width: control.activeFocus ? 2 : 1
        border.color: control.activeFocus ? "#16A5AC" : control.hovered ? "#9ECFCF" : "#DCE6EA"
        Behavior on border.color { ColorAnimation { duration: 120 } }
    }
}
