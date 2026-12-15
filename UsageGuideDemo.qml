import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Rectangle {
    id: root
    objectName: "usageGuideDemo"
    property int stepIndex: 0
    property string controlText
    property string resultText
    property bool running: false
    property int phase: 0
    readonly property bool listExpanded: stepIndex === 0 && phase >= 2 && phase < 5
    readonly property bool finished: phase >= 5

    implicitHeight: 248
    radius: 10
    color: "#F2F8F9"
    border.color: "#D5E4E9"
    clip: true

    function replay() {
        phase = 0
        if (running)
            demonstration.restart()
    }
    onStepIndexChanged: replay()
    onRunningChanged: {
        if (running)
            replay()
        else
            demonstration.stop()
    }

    Timer {
        id: demonstration
        interval: 650
        repeat: true
        onTriggered: {
            root.phase += 1
            if (root.finished)
                stop()
        }
    }

    AppLabel {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 14
        text: qsTr("操作演示（示例数据）")
        color: "#718995"
    }

    Item {
        id: demoControl
        objectName: "guideDemoControl"
        x: 20
        y: 48
        width: root.stepIndex === 0 ? Math.min(240, root.width - 48) : 148
        height: root.stepIndex === 0 ? 36 : 34

        Rectangle {
            anchors.fill: parent
            visible: root.stepIndex === 0
            radius: 8
            color: "#FFFFFF"
            border.width: root.phase >= 1 && !root.finished ? 2 : 1
            border.color: root.phase >= 1 && !root.finished ? "#EAA82C" : "#CEE6E5"
            AppLabel {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 30
                verticalAlignment: Text.AlignVCenter
                text: root.finished ? qsTr("示例版本 B") : root.controlText
            }
            AppLabel {
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                text: root.listExpanded ? "⌃" : "⌄"
            }
            MouseArea {
                anchors.fill: parent
                onClicked: root.phase = 2
            }
        }

        // 复用真实启停按钮的组件、尺寸及状态配色，仅连接演示状态。
        AppButton {
            objectName: "guideDemoAction"
            anchors.fill: parent
            visible: root.stepIndex > 0
            text: root.controlText
            primary: root.stepIndex === 1 || root.stepIndex === 3
            destructive: root.stepIndex === 2 || root.stepIndex === 4
            down: root.phase === 2
            onClicked: root.phase = 5
        }
    }

    Rectangle {
        x: demoControl.x
        y: demoControl.y + demoControl.height + 4
        width: demoControl.width
        height: 102
        color: "#FFFFFF"
        border.color: "#CEE6E5"
        radius: 6
        visible: root.listExpanded
        Column {
            anchors.fill: parent
            Repeater {
                model: [qsTr("示例版本 A"), qsTr("示例版本 B"), qsTr("示例版本 C")]
                Rectangle {
                    width: demoControl.width
                    height: 34
                    color: index === 1 && root.phase >= 3 ? "#CDEAE9" : "transparent"
                    AppLabel {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        verticalAlignment: Text.AlignVCenter
                        text: modelData
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: root.phase = 5
                    }
                }
            }
        }
    }

    // 光标仅存在于演示画布内，不会向真实控件发送鼠标事件。
    Item {
        objectName: "guideDemoCursor"
        x: root.stepIndex === 0 ? demoControl.x + demoControl.width - 25 : demoControl.x + 110
        y: root.stepIndex === 0 && root.phase >= 3 && root.phase < 5 ? 144 : 64
        width: 22
        height: 28
        visible: root.phase >= 1 && !root.finished
        Behavior on y { NumberAnimation { duration: 300 } }
        Canvas {
            anchors.fill: parent
            onPaint: {
                var context = getContext("2d")
                context.clearRect(0, 0, width, height)
                context.beginPath()
                context.moveTo(2, 2)
                context.lineTo(2, 23)
                context.lineTo(8, 18)
                context.lineTo(12, 26)
                context.lineTo(16, 24)
                context.lineTo(12, 16)
                context.lineTo(20, 16)
                context.closePath()
                context.fillStyle = "#FFFFFF"
                context.strokeStyle = "#254F5B"
                context.lineWidth = 1.5
                context.fill()
                context.stroke()
            }
        }
        Rectangle {
            anchors.centerIn: parent
            width: 32
            height: width
            radius: width / 2
            color: "#40EAA82C"
            border.color: "#EAA82C"
            visible: root.phase === 2 || root.phase === 4
        }
    }

    AppLabel {
        objectName: "guideDemoStatus"
        x: 20
        y: 198
        width: root.width - 40
        text: root.finished ? qsTr("演示结果：") + root.resultText
            : root.stepIndex === 0 ? (root.listExpanded ? qsTr("展开列表后，点击需要的版本") : qsTr("点击版本下拉框"))
            : root.phase >= 2 ? qsTr("点击后，等待按钮旁的状态更新…") : qsTr("找到按钮并点击")
        color: root.finished ? "#16825F" : "#718995"
        wrapMode: Text.WordWrap
    }
}
