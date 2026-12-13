import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Item {
    ScrollView {
        id: pageScroll
        anchors.fill: parent
        anchors.margins: 20
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
            width: pageScroll.availableWidth
            // 整页可滚动，较小窗口也能看到检测信息、按钮和结果。
            spacing: 10

            AppLabel {
                text: qsTr("路径替换功能")
                font.pixelSize: 22
                font.bold: true
            }

            AppField {
                objectName: "currentServerPath"
                Layout.fillWidth: true
                readOnly: true
                selectByMouse: true
                text: gameController.gameCenterDir
                placeholderText: qsTr("请选择版本")
            }

            AppLabel { text: qsTr("配置文件中识别到的服务端路径") }

            StatusIndicator {
                objectName: "automaticPathStatus"
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                visible: gameController.pathResultStatus !== 0
                status: gameController.pathResultStatus
                statusMessage: gameController.pathResultMessage.split("\n")[0]
                statusDetails: gameController.pathResultMessage
            }

            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 110
                clip: true
                contentWidth: availableWidth
                AppTextArea {
                    objectName: "detectedPaths"
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    textFormat: TextEdit.RichText
                    text: gameController.detectedPathsHtml
                    placeholderText: qsTr("选择版本后按版本清单检查配置文件")
                }
            }

            StatusIndicator {
                objectName: "pathStatusMessage"
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(28, implicitHeight)
                wrapMessage: true
                status: gameController.pathStatus === 1 ? 2 : gameController.pathStatus === 3 ? 3 : 0
                statusMessage: gameController.pathStatusMessage
            }

            AppLabel {
                objectName: "pathReplacementScope"
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("仅检查所选版本的 %1 个文件\n%2")
                      .arg(gameController.pathReplacementFiles.length)
                      .arg(gameController.pathReplacementFiles.join("  ·  "))
            }

            AppButton {
                objectName: "replacePaths"
                primary: true
                text: qsTr("路径替换")
                enabled: !gameController.busy
                onClicked: gameController.replacePaths()
            }

            Repeater {
                model: gameController.pathResults
                StatusIndicator {
                    objectName: "pathFileResult" + index
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.max(28, implicitHeight)
                    wrapMessage: true
                    status: modelData.status
                    statusMessage: modelData.file + "：" + modelData.message
                }
            }

            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 160
                clip: true
                contentWidth: availableWidth

                AppTextArea {
                    objectName: "pathReport"
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    textFormat: TextEdit.RichText
                    text: gameController.pathReportHtml
                    placeholderText: qsTr("选择版本后自动检查并按需配置路径，在此查看修改前后的内容和结果，也可手动执行路径替换。")
                    background: Rectangle {
                        color: "#F7FAFB"
                        border.color: "#DFE9ED"
                        radius: 6
                    }
                }
            }
        }
    }
}
