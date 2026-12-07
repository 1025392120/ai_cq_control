import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Item {
    onVisibleChanged: {
        if (visible && !gameController.busy)
            gameController.refreshPatchStatus()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 20
        spacing: 10

        Label {
            text: qsTr("客户端补丁")
            font.pixelSize: 24
            font.bold: true
        }

        Label {
            text: qsTr("当前补丁：%1").arg(gameController.patchStatus)
            font.bold: true
            Layout.fillWidth: true
            wrapMode: Text.Wrap
        }

        Label { text: qsTr("补丁来源") }
        TextField {
            Layout.fillWidth: true
            readOnly: true
            selectByMouse: true
            text: gameController.patchDir
            placeholderText: qsTr("请选择版本")
        }

        Label { text: qsTr("共享客户端目录") }
        TextField {
            Layout.fillWidth: true
            readOnly: true
            selectByMouse: true
            text: gameController.clientDir
        }

        RowLayout {
            Button {
                objectName: "installPatch"
                text: qsTr("安装所选补丁")
                enabled: !gameController.busy
                onClicked: gameController.installPatch()
            }
            Button {
                objectName: "uninstallPatch"
                text: qsTr("卸载当前补丁")
                enabled: !gameController.busy
                onClicked: gameController.uninstallPatch()
            }
            Button {
                visible: gameController.pendingPatch
                text: qsTr("恢复补丁事务")
                enabled: !gameController.busy
                onClicked: gameController.recoverPatch()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 16
            Button {
                objectName: "startPatchedClient"
                text: qsTr("启动客户端")
                enabled: !gameController.busy
                onClicked: gameController.startPatchedClient()
            }
            StatusIndicator {
                Layout.fillWidth: true
                Layout.preferredHeight: 28
                status: gameController.clientStatus
                statusMessage: gameController.clientStatusMessage
            }
        }

        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: qsTr("此处启动共享客户端，需要先安装所选版本补丁。")
        }

        ProgressBar {
            Layout.fillWidth: true
            visible: gameController.patchRunning
            to: 100
            value: gameController.patchProgress
        }

        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            TextArea {
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                text: gameController.patchResult
                placeholderText: qsTr("安装、卸载和恢复的进度会显示在这里。")
                background: Rectangle {
                    color: "#F7F8FA"
                    border.color: "#E4E7ED"
                    radius: 6
                }
            }
        }
    }
}
