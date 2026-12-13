import QtQuick 2.15
import QtQuick.Controls 2.15

Row {
    id: root
    property int status: 0 // 0等待 1处理中 2成功 3失败
    property string statusMessage: ""
    property string statusDetails: statusMessage
    property bool wrapMessage: false
    property real iconSize: Math.max(16, Math.min(22, height * 0.7))
    spacing: 9

    Item {
        id: iconArea
        width: root.iconSize
        height: root.iconSize
        anchors.verticalCenter: parent.verticalCenter

        Item {
            id: spinner
            anchors.fill: parent
            visible: root.status === 1
            Repeater {
                model: 10
                Rectangle {
                    width: Math.max(2, spinner.width * 0.17)
                    height: width
                    radius: width / 2
                    color: "#109499"
                    opacity: 0.18 + index * 0.082
                    x: spinner.width / 2 + Math.cos(index * Math.PI / 5) * spinner.width * 0.38 - width / 2
                    y: spinner.height / 2 + Math.sin(index * Math.PI / 5) * spinner.height * 0.38 - height / 2
                }
            }
            RotationAnimation on rotation {
                from: 0
                to: 360
                duration: 900
                loops: Animation.Infinite
                running: root.status === 1
            }
        }
        Rectangle {
            anchors.centerIn: parent
            width: parent.width
            height: width
            radius: width / 2
            visible: root.status === 2 || root.status === 3
            color: root.status === 2 ? "#1C9B79" : "#CE5267"
            Text {
                anchors.centerIn: parent
                text: root.status === 2 ? "✓" : "!"
                color: "white"
                font.bold: true
                font.pixelSize: Math.max(11, parent.height * 0.7)
            }
        }
    }
    Text {
        objectName: "statusText"
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(0, root.width - iconArea.width - root.spacing)
        // 不换行的状态只显示一行，完整错误中的换行符不能撑出提示区域。
        text: root.wrapMessage ? root.statusMessage : root.statusMessage.replace(/[\r\n]+/g, " ")
        textFormat: Text.PlainText
        color: root.status === 3 ? "#BA455A" : root.status === 2 ? "#198568" : "#718995"
        font.family: "Microsoft YaHei UI"
        font.pixelSize: 13
        elide: root.wrapMessage ? Text.ElideNone : Text.ElideRight
        wrapMode: root.wrapMessage ? Text.Wrap : Text.NoWrap
        verticalAlignment: Text.AlignVCenter
        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
            ToolTip.visible: containsMouse && root.status >= 2
            ToolTip.text: root.statusDetails
        }
    }
}
