import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Item {
    component LaunchRow: RowLayout {
        id: launchRow

        property alias buttonName: launchButton.objectName
        property alias buttonText: launchButton.text
        property alias status: indicator.status
        property alias statusMessage: indicator.statusMessage
        signal requested()

        Layout.fillWidth: true
        spacing: 16

        AppButton {
            id: launchButton
            primary: objectName === "startServer" || objectName === "startClient"
            destructive: objectName === "stopServer" || objectName === "stopClient"
            Layout.preferredWidth: 148
            Layout.preferredHeight: 34
            enabled: !gameController.busy
            onClicked: launchRow.requested()
        }

        StatusIndicator {
            id: indicator
            Layout.fillWidth: true
            Layout.preferredHeight: 34
        }
    }

    ScrollView {
        id: scroll
        anchors.fill: parent
        anchors.margins: 20
        clip: true
        contentWidth: availableWidth

        ColumnLayout {
            width: scroll.availableWidth
            spacing: 9

            AppLabel {
                text: qsTr("启动游戏")
                font.pixelSize: 22
                font.bold: true
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 10
                rowSpacing: 8

                Repeater {
                    model: [
                        { label: qsTr("服务端所在目录"), value: gameController.gameCenterDir },
                        { label: qsTr("服务端启动程序"), value: gameController.gameCenterExe },
                        { label: qsTr("远程登录器"), value: gameController.remoteLauncher },
                        { label: qsTr("客户端启动程序"), value: gameController.versionClientExe }
                    ]
                    delegate: RowLayout {
                        Layout.columnSpan: 2
                        Layout.fillWidth: true
                        spacing: 10

                        AppLabel {
                            Layout.preferredWidth: 106
                            text: modelData.label
                            font.bold: true
                        }
                        AppField {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 32
                            topPadding: 2
                            bottomPadding: 2
                            selectByMouse: true
                            readOnly: true
                            text: modelData.value
                            placeholderText: qsTr("请选择版本")
                            ToolTip.visible: hovered && text.length > 0
                            ToolTip.text: text
                        }
                    }
                }
            }

            RowLayout {
                objectName: "serverLaunchRow"
                Layout.fillWidth: true
                spacing: 16

                AppButton {
                    objectName: "startServer"
                    primary: true
                    text: qsTr("启动服务端")
                    Layout.preferredWidth: 148
                    Layout.preferredHeight: 34
                    Layout.alignment: Qt.AlignTop
                    enabled: !gameController.busy
                    onClicked: gameController.startGameCenter()
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    StatusIndicator {
                        objectName: "serverStartStatus"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 34
                        status: gameController.startStatus
                        statusMessage: gameController.startStatusMessage
                    }

                    StatusIndicator {
                        objectName: "automaticConfigurationStatus"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 28
                        visible: status !== 0
                        status: gameController.gameCenterConfiguration.status
                        statusMessage: status === 1 ? qsTr("正在执行自动配置…")
                            : status === 2 ? qsTr("自动配置成功") : qsTr("自动配置失败")
                        statusDetails: gameController.gameCenterConfiguration.statusMessage
                    }
                }
            }

            LaunchRow {
                buttonName: "stopServer"
                buttonText: qsTr("关闭服务端")
                status: gameController.stopStatus
                statusMessage: gameController.stopStatusMessage
                onRequested: gameController.stopGameCenter()
            }

            LaunchRow {
                buttonName: "startClient"
                buttonText: qsTr("启动客户端")
                status: gameController.versionClientStatus
                statusMessage: gameController.versionClientMessage
                onRequested: gameController.startClient()
            }

            LaunchRow {
                buttonName: "stopClient"
                buttonText: qsTr("关闭客户端")
                status: gameController.clientStopStatus
                statusMessage: gameController.clientStopMessage
                onRequested: gameController.stopClient()
            }

            AppLabel {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("首次启动会生成所选版本的独立客户端，后续复用并保留设置。启动时先启动远程登录器，关闭时先关闭客户端。")
            }
        }
    }
}
