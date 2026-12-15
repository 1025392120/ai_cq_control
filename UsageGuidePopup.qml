import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Popup {
    id: root
    objectName: "usageGuidePopup"
    property var controller
    width: Math.min(620, parent ? parent.width - 32 : 620)
    height: Math.min(670, parent ? parent.height - 32 : 670)
    x: parent ? (parent.width - width) / 2 : 0
    y: parent ? (parent.height - height) / 2 : 0
    padding: 20
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape
    onClosed: {
        if (controller && controller.active)
            controller.defer()
    }

    Connections {
        target: root.controller
        function onActiveChanged() {
            if (root.controller.active)
                root.open()
            else
                root.close()
        }
    }

    background: Rectangle {
        color: "#FFFFFF"
        radius: 12
        border.color: "#CEE6E5"
    }

    contentItem: ColumnLayout {
        spacing: 12
        AppLabel {
            objectName: "usageGuideTitle"
            Layout.fillWidth: true
            text: root.controller ? qsTr("操作步骤 · %1/%2  %3")
                .arg(root.controller.stepIndex + 1).arg(root.controller.stepCount).arg(root.controller.title) : ""
            font.pixelSize: 20
            font.bold: true
            wrapMode: Text.WordWrap
        }
        ProgressBar {
            Layout.fillWidth: true
            from: 0
            to: root.controller ? root.controller.stepCount : 5
            value: root.controller ? root.controller.stepIndex + 1 : 0
        }
        ScrollView {
            id: guideScroll
            objectName: "usageGuideScroll"
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: guideScroll.availableWidth
                spacing: 14
                AppLabel {
                    Layout.fillWidth: true
                    text: qsTr("下面是模拟演示，不会选择真实版本，也不会启动或关闭服务端、客户端。")
                    color: "#718995"
                    wrapMode: Text.WordWrap
                }
                AppLabel {
                    objectName: "usageGuideInstructions"
                    Layout.fillWidth: true
                    text: root.controller ? root.controller.instructions : ""
                    wrapMode: Text.WordWrap
                    lineHeight: 1.4
                }
                UsageGuideDemo {
                    id: demo
                    Layout.fillWidth: true
                    stepIndex: root.controller ? root.controller.stepIndex : 0
                    controlText: root.controller ? root.controller.controlText : ""
                    resultText: root.controller ? root.controller.demoResult : ""
                    running: root.visible
                }
                AppLabel {
                    objectName: "usageGuideError"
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
                objectName: "usageGuidePrevious"
                text: qsTr("上一步")
                enabled: root.controller && root.controller.stepIndex > 0
                onClicked: root.controller.previous()
            }
            AppButton {
                objectName: "usageGuideReplay"
                text: qsTr("重新演示")
                onClicked: demo.replay()
            }
            AppButton {
                objectName: "usageGuideNext"
                primary: true
                text: root.controller && root.controller.stepIndex === root.controller.stepCount - 1
                    ? qsTr("完成演示") : qsTr("下一步")
                onClicked: root.controller.next()
            }
            AppButton {
                objectName: "usageGuideDefer"
                text: qsTr("关闭演示")
                onClicked: root.controller.defer()
            }
        }
        AppLabel {
            Layout.fillWidth: true
            text: qsTr("可随时点击标题栏“操作步骤”再次观看，此演示不会改变首次使用引导的开关。")
            color: "#718995"
            wrapMode: Text.WordWrap
        }
    }
}
