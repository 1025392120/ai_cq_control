import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Rectangle {
    id: root
    objectName: "usageGuideBoard"
    property var controller
    color: "#FFFFFF"
    radius: 12
    border.color: "#53BFAE"
    border.width: 2

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 10
        AppLabel {
            objectName: "guideBoardTitle"
            Layout.fillWidth: true
            text: root.controller ? qsTr("使用引导 %1/%2 · %3")
                .arg(root.controller.stepIndex + 1).arg(root.controller.stepCount).arg(root.controller.title) : ""
            font.pixelSize: 18
            font.bold: true
            wrapMode: Text.WordWrap
        }
        ScrollView {
            id: boardScroll
            objectName: "guideBoardScroll"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            contentWidth: availableWidth
            contentHeight: boardContent.implicitHeight
            clip: true
            ColumnLayout {
                id: boardContent
                width: boardScroll.availableWidth
                spacing: 12
                AppLabel {
                    Layout.fillWidth: true
                    text: qsTr("发光边框内是当前功能。请先观看下方步骤和模拟演示。")
                    color: "#167C82"
                    wrapMode: Text.WordWrap
                }
                AppLabel {
                    objectName: "guideBoardInstructions"
                    Layout.fillWidth: true
                    text: root.controller ? root.controller.instructions : ""
                    wrapMode: Text.WordWrap
                    lineHeight: 1.35
                }
                UsageGuideDemo {
                    id: demo
                    Layout.fillWidth: true
                    stepIndex: root.controller ? root.controller.stepIndex : 0
                    controlText: root.controller ? root.controller.controlText : ""
                    resultText: root.controller ? root.controller.demoResult : ""
                    running: root.visible && root.controller && root.controller.active
                }
                AppLabel {
                    Layout.fillWidth: true
                    text: root.controller ? root.controller.errorMessage : ""
                    visible: text.length > 0
                    color: "#BD4055"
                    wrapMode: Text.WrapAnywhere
                }
            }
        }
        Flow {
            Layout.fillWidth: true
            Layout.preferredHeight: childrenRect.height
            spacing: 8
            AppButton {
                objectName: "guideBoardPrevious"
                implicitWidth: 96
                text: qsTr("上一步")
                enabled: root.controller && root.controller.stepIndex > 0
                onClicked: root.controller.previous()
            }
            AppButton {
                objectName: "guideBoardReplay"
                implicitWidth: 96
                text: qsTr("重新演示")
                onClicked: demo.replay()
            }
            AppButton {
                objectName: "guideBoardNext"
                implicitWidth: 96
                primary: true
                text: root.controller && root.controller.stepIndex === root.controller.stepCount - 1
                    ? qsTr("完成引导") : qsTr("下一步")
                onClicked: root.controller.next()
            }
            AppButton {
                objectName: "guideBoardDefer"
                implicitWidth: 96
                text: qsTr("下次再看")
                onClicked: root.controller.defer()
            }
        }
        AppLabel {
            Layout.fillWidth: true
            text: qsTr("引导期间仅模拟操作，不执行真实功能。完成后自动关闭引导开关。")
            color: "#718995"
            wrapMode: Text.WordWrap
        }
    }
}
