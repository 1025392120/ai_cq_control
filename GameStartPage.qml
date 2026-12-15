import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Item {
    id: root
    property real guideSavedScrollY: 0

    function guideTarget(step) {
        if (step === 1) return startServerButton
        if (step === 2) return stopServerRow.guideButton
        if (step === 3) return startClientRow.guideButton
        if (step === 4) return stopClientRow.guideButton
        return null
    }

    function revealGuideTarget(step) {
        var target = guideTarget(step)
        var view = scroll.contentItem
        if (!target || !view || !view.contentItem) return
        var position = target.mapToItem(view.contentItem, 0, 0)
        view.contentY = Math.max(0, Math.min(view.contentHeight - view.height,
            position.y - view.height / 2 + target.height / 2))
    }

    function beginGuide() {
        guideSavedScrollY = scroll.contentItem.contentY
    }

    function endGuide() {
        scroll.contentItem.contentY = guideSavedScrollY
    }

    component FilterButton: AppButton {
        id: filterButton
        property bool fileOpen: false
        width: 160
        height: 34
        enabled: !gameController.busy && gameController.selectedVersion.length > 0
        opacity: enabled ? 1 : 0.55
        contentItem: Text {
            text: filterButton.text
            color: "white"
            font: filterButton.font
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: 8
            color: filterButton.fileOpen
                ? (filterButton.down ? "#B64053" : "#CE5267")
                : (filterButton.down ? "#147C60" : "#1C9B79")
            border.width: filterButton.visualFocus ? 2 : 0
            border.color: "#365362"
        }
    }

    component LaunchRow: RowLayout {
        id: launchRow

        property alias buttonName: launchButton.objectName
        property alias guideButton: launchButton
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

            Flow {
                objectName: "launchToolsRow"
                Layout.fillWidth: true
                Layout.preferredHeight: childrenRect.height
                spacing: 10

                AppLabel {
                    width: 110
                    height: 34
                    text: qsTr("启动游戏")
                    font.pixelSize: 22
                    font.bold: true
                    verticalAlignment: Text.AlignVCenter
                }
                AppButton {
                    objectName: "gmAssistant"
                    width: 132
                    height: 34
                    primary: true
                    text: qsTr("GM充值助手")
                    enabled: !gameController.busy
                    onClicked: gameController.launchTools.startGmAssistant()
                }
                FilterButton {
                    objectName: "itemFilter"
                    fileOpen: gameController.launchTools.itemFilterOpen
                    text: fileOpen ? qsTr("关闭物品过滤文件") : qsTr("打开物品过滤文件")
                    onClicked: gameController.toggleItemFilter()
                }
                FilterButton {
                    objectName: "monsterFilter"
                    fileOpen: gameController.launchTools.monsterFilterOpen
                    text: fileOpen ? qsTr("关闭怪物过滤文件") : qsTr("打开怪物过滤文件")
                    onClicked: gameController.toggleMonsterFilter()
                }
            }

            StatusIndicator {
                objectName: "launchToolsStatus"
                Layout.fillWidth: true
                Layout.preferredHeight: 28
                visible: status !== 0
                status: gameController.launchTools.status
                statusMessage: gameController.launchTools.message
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
                    id: startServerButton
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
                id: stopServerRow
                buttonName: "stopServer"
                buttonText: qsTr("关闭服务端")
                status: gameController.stopStatus
                statusMessage: gameController.stopStatusMessage
                onRequested: gameController.stopGameCenter()
            }

            LaunchRow {
                id: startClientRow
                buttonName: "startClient"
                buttonText: qsTr("启动客户端")
                status: gameController.versionClientStatus
                statusMessage: gameController.versionClientMessage
                onRequested: gameController.startClient()
            }

            LaunchRow {
                id: stopClientRow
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
