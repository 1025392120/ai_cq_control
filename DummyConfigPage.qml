
import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Item {
    id: root

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 24
        spacing: 18

        AppLabel {
            text: qsTr("假人配置")
            font.pixelSize: 22
            font.bold: true
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true

            radius: 8
            color: "#F7FAFB"
            border.color: "#DFE9ED"

            Column {
                anchors.centerIn: parent
                spacing: 12

                AppLabel {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("假人配置")
                    font.pixelSize: 20
                    font.bold: true
                    color: "#303133"
                }

                AppLabel {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("此页面用于后续添加假人配置功能")
                    font.pixelSize: 14
                    color: "#909399"
                }
            }
        }
    }
}
