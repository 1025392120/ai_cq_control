import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Item {
    ScrollView {
        id: pageScroll
        anchors.fill: parent
        anchors.margins: 12
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
            width: pageScroll.availableWidth
            // 整页可滚动，较小窗口也能看到检测信息、按钮和结果。
            spacing: 10

            Label {
                text: qsTr("路径替换功能")
                font.pixelSize: 24
                font.bold: true
            }

            TextField {
                objectName: "currentServerPath"
                Layout.fillWidth: true
                readOnly: true
                selectByMouse: true
                text: gameController.gameCenterDir
                placeholderText: qsTr("请选择版本")
            }

            Label { text: qsTr("配置文件中识别到的服务端路径") }

            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 110
                clip: true
                contentWidth: availableWidth
                TextArea {
                    objectName: "detectedPaths"
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    textFormat: TextEdit.PlainText
                    text: gameController.detectedPaths
                    placeholderText: qsTr("选择版本后自动检查四个配置文件")
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Label {
                    objectName: "pathStatusIcon"
                    text: gameController.pathStatus === 1 ? "●" : gameController.pathStatus === 0 ? "○" : "⚠"
                    color: gameController.pathStatus === 3 ? "#DC291C" : "#17A34A"
                    font.pixelSize: 22
                }
                Label {
                    objectName: "pathStatusMessage"
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: gameController.pathStatusMessage
                }
            }

            Label {
                objectName: "pathReplacementScope"
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("仅检查所选版本的 %1 个文件\n%2")
                      .arg(gameController.pathReplacementFiles.length)
                      .arg(gameController.pathReplacementFiles.join("  ·  "))
            }

            Button {
                objectName: "replacePaths"
                text: qsTr("路径替换")
                enabled: !gameController.busy
                onClicked: gameController.replacePaths()
            }

            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 160
                clip: true
                contentWidth: availableWidth

                TextArea {
                    objectName: "pathReport"
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    textFormat: TextEdit.PlainText
                    text: gameController.pathReport
                    placeholderText: qsTr("选择版本并点击路径替换，查看每处修改前后的内容和结果。")
                    background: Rectangle {
                        color: "#F7F8FA"
                        border.color: "#E4E7ED"
                        radius: 6
                    }
                }
            }
        }
    }
}
