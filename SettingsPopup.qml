import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Popup {
    id: root

    property var controller

    objectName: "settingsPopup"
    width: Math.min(420, parent ? parent.width - 32 : 420)
    height: Math.min(520, parent ? parent.height - 32 : 520)
    x: parent ? (parent.width - width) / 2 : 0
    y: parent ? (parent.height - height) / 2 : 0
    padding: 24
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        color: "#FFFFFF"
        radius: 12
        border.color: "#CEE6E5"
    }

    contentItem: ColumnLayout {
        spacing: 16

        RowLayout {
            Layout.fillWidth: true

            AppLabel {
                Layout.fillWidth: true
                text: qsTr("设置")
                font.pixelSize: 20
                font.bold: true
            }

            AppButton {
                objectName: "closeSettings"
                text: qsTr("关闭")
                onClicked: root.close()
            }
        }

        ScrollView {
            id: settingsScroll
            objectName: "settingsScroll"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            contentWidth: availableWidth
            contentHeight: settingsContent.implicitHeight

            ColumnLayout {
                id: settingsContent
                width: settingsScroll.availableWidth
                spacing: 12

                CheckBox {
                    objectName: "autoConfigureGameCenterCheck"
                    text: qsTr("执行自动配置功能")
                    checked: root.controller ? root.controller.autoConfigureGameCenter : false
                    enabled: root.controller && !root.controller.busy
                    font.family: "Microsoft YaHei UI"
                    font.pixelSize: 14
                    onCheckedChanged: {
                        if (root.controller && root.controller.autoConfigureGameCenter !== checked)
                            root.controller.autoConfigureGameCenter = checked
                    }
                }

                AppLabel {
                    Layout.fillWidth: true
                    text: qsTr("修改后自动保存。勾选时，先完成配置向导，再启动游戏服务器。")
                    color: "#718995"
                    wrapMode: Text.WordWrap
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: "#D5E4E9"
                }

                CheckBox {
                    objectName: "usageGuideEnabledCheck"
                    text: qsTr("启动时显示使用引导")
                    checked: root.controller ? root.controller.usageGuide.enabled : false
                    font.family: "Microsoft YaHei UI"
                    font.pixelSize: 14
                    onToggled: root.controller.usageGuide.enabled = checked
                }

                AppLabel {
                    Layout.fillWidth: true
                    text: qsTr("开启后下次启动显示；完成全部引导后自动关闭。")
                    color: "#718995"
                    wrapMode: Text.WordWrap
                }

                AppLabel {
                    Layout.fillWidth: true
                    text: root.controller ? root.controller.usageGuide.errorMessage : ""
                    visible: text.length > 0
                    color: "#BD4055"
                    wrapMode: Text.WrapAnywhere
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: "#D5E4E9"
                }

                AppLabel {
                    text: qsTr("导航栏显示功能")
                    font.bold: true
                }

                Repeater {
                    model: root.controller ? root.controller.navigationPages : []

                    CheckBox {
                        objectName: "navigationCheck_" + modelData.id
                        Layout.fillWidth: true
                        text: modelData.name
                        checked: root.controller && root.controller.visibleNavigationPages.indexOf(modelData.id) >= 0
                        font.family: "Microsoft YaHei UI"
                        font.pixelSize: 14
                        onToggled: root.controller.setNavigationPageVisible(modelData.id, checked)
                    }
                }

                AppLabel {
                    Layout.fillWidth: true
                    text: qsTr("勾选后显示对应功能，按固定顺序排列。修改后自动保存。")
                    color: "#718995"
                    wrapMode: Text.WordWrap
                }
            }
        }
    }
}
