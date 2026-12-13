import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Item {
    id: root

    ScrollView {
        id: pageScroll

        objectName: "serverIdPageScroll"
        anchors.fill: parent
        clip: true
        contentWidth: availableWidth
        contentHeight: pageColumn.height + 48
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        Column {
            id: pageColumn

            x: 24
            y: 24
            width: Math.max(0, pageScroll.availableWidth - 48)
            spacing: 16

            ColumnLayout {
                id: settingsColumn

                width: parent.width
                spacing: 16

                AppLabel {
                    text: qsTr("环境安装")
                    font.pixelSize: 22
                    font.bold: true
                }

                AppLabel {
                    text: qsTr("ServerID登记服务器")
                    font.pixelSize: 17
                    font.bold: true
                    color: "#355865"
                }

                AppLabel {
                    Layout.fillWidth: true
                    text: qsTr("按顺序以管理员权限安装、启动和检查状态。已安装或已运行时会显示说明并跳过重复操作；返回内容和退出码显示在下方，状态查询返回内容包含 State=Running 即表示成功。请确认 Windows 管理员权限提示。")
                    color: "#718995"
                    wrapMode: Text.WordWrap
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: "#E1EBEF"
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 18
                    rowSpacing: 14

                    AppLabel {
                        text: qsTr("1. OLRegServer.exe /install")
                        Layout.fillWidth: true
                    }

                    StatusIndicator {
                        Layout.preferredWidth: 300
                        Layout.preferredHeight: 28
                        status: gameController.serverIdInstallStatus
                        statusMessage: gameController.serverIdInstallMessage
                    }

                    AppLabel {
                        text: qsTr("2. OLRegServer.exe /start")
                        Layout.fillWidth: true
                    }

                    StatusIndicator {
                        Layout.preferredWidth: 300
                        Layout.preferredHeight: 28
                        status: gameController.serverIdStartStatus
                        statusMessage: gameController.serverIdStartMessage
                    }

                    AppLabel {
                        text: qsTr("3. OLRegServer.exe /state")
                        Layout.fillWidth: true
                    }

                    StatusIndicator {
                        Layout.preferredWidth: 300
                        Layout.preferredHeight: 28
                        status: gameController.serverIdStateStatus
                        statusMessage: gameController.serverIdStateMessage
                    }

                }

                AppButton {
                    objectName: "registerServerId"
                    text: gameController.serverIdBusy ? qsTr("正在登记...") : qsTr("开始登记 ServerID 服务器")
                    primary: true
                    enabled: !gameController.busy
                    Layout.preferredHeight: 40
                    onClicked: gameController.registerServerId()
                }

                AppLabel {
                    objectName: "serverIdTranscriptLabel"
                    text: qsTr("执行明细")
                    font.bold: true
                    color: "#355865"
                }

            }

            ScrollView {
                objectName: "serverIdTranscriptView"
                width: parent.width
                // 明细使用剩余高度，避免与上方设置区域的自然高度形成循环绑定。
                height: Math.max(180, root.height - settingsColumn.height - pageColumn.spacing - 48)
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                AppTextArea {
                    objectName: "serverIdTranscript"
                    readOnly: true
                    text: gameController.serverIdTranscript
                    placeholderText: qsTr("点击上方按钮后，这里显示执行命令、工作目录、退出码和返回内容。")
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                    font.family: "Consolas"
                    font.pixelSize: 12
                    color: "#304B55"

                    background: Rectangle {
                        radius: 6
                        color: "#F5F8F9"
                        border.color: "#D7E4E8"
                    }

                }

            }

        }

    }

}
