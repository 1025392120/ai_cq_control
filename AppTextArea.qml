import QtQuick 2.15
import QtQuick.Controls 2.15

TextArea {
    id: control
    padding: 12
    font.family: "Microsoft YaHei UI"
    font.pixelSize: 12
    color: "#365362"
    placeholderTextColor: "#96AAB5"
    selectionColor: "#BDEAE5"
    selectedTextColor: "#153D45"
    background: Rectangle {
        color: "#F7FAFB"
        radius: 8
        border.color: control.activeFocus ? "#16A5AC" : "#DFE9ED"
    }
}
