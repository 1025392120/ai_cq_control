import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

ScrollView {
    id: page
    clip: true
    padding: 20
    contentWidth: availableWidth

    ColumnLayout {
        width: page.availableWidth
        spacing: 12

        AppLabel {
            text: qsTr("版本启动")
            font.pixelSize: 22
            font.bold: true
        }

        AppLabel {
            Layout.fillWidth: true
            font.pixelSize: 14
            wrapMode: Text.WordWrap
            text: qsTr("首次启动会生成所选版本的客户端，后续直接启动已有客户端。与“启动游戏”中的“启动客户端”使用相同功能，先启动对应远程登录器。关闭请使用“启动游戏”中的“关闭客户端”。")
        }

        GridLayout {
            columns: 2
            columnSpacing: 12
            rowSpacing: 8
            Layout.fillWidth: true

            AppLabel { text: qsTr("原始客户端") }
            AppField {
                Layout.fillWidth: true
                text: gameController.clientDir
                readOnly: true
                selectByMouse: true
            }

            AppLabel { text: qsTr("所选版本补丁") }
            AppField {
                Layout.fillWidth: true
                text: gameController.patchDir
                placeholderText: qsTr("请选择版本")
                readOnly: true
                selectByMouse: true
            }
            AppLabel { text: qsTr("版本客户端") }
            AppField {
                Layout.fillWidth: true
                text: gameController.versionClientDir
                placeholderText: qsTr("请选择版本")
                readOnly: true
                selectByMouse: true
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 16

            AppButton {
                objectName: "startVersionClient"
                primary: true
                text: qsTr("启动所选版本")
                enabled: !gameController.busy && gameController.versionIndex > 0
                onClicked: gameController.startVersionClient()
            }

            StatusIndicator {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                status: gameController.versionClientStatus
                statusMessage: gameController.versionClientMessage
            }
        }
    }
}
