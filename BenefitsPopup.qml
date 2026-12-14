import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

Popup {
    id: root
    objectName: "benefitsPopup"
    width: Math.min(480, parent ? parent.width - 32 : 480)
    height: Math.min(640, parent ? parent.height - 32 : 640)
    x: parent ? (parent.width - width) / 2 : 0
    y: parent ? (parent.height - height) / 2 : 0
    padding: 20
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
        spacing: 14
        RowLayout {
            Layout.fillWidth: true
            AppLabel {
                Layout.fillWidth: true
                text: qsTr("福利")
                font.pixelSize: 20
                font.bold: true
                color: "#BC3844"
            }
            AppButton {
                objectName: "closeBenefits"
                text: qsTr("关闭")
                onClicked: root.close()
            }
        }

        ScrollView {
            id: benefitsScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth

            ColumnLayout {
                width: benefitsScroll.availableWidth
                spacing: 14
                AppLabel {
                    objectName: "benefitsMessage"
                    Layout.fillWidth: true
                    text: qsTr("使用过程中有任何问题都可以添加下的QQ群找群主解决！\n群内架设有免费的合击版本可以体验！！！\n球球群：\n1060021803 加群密码:123456")
                    textFormat: Text.PlainText
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    font.pixelSize: 14
                    lineHeight: 1.35
                }
                Image {
                    objectName: "benefitsGroupImage"
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(310, benefitsScroll.availableWidth)
                    Layout.preferredHeight: sourceSize.width > 0
                        ? Layout.preferredWidth * sourceSize.height / sourceSize.width : 0
                    source: "qrc:/images/benefits-group.png"
                    fillMode: Image.PreserveAspectFit
                    mipmap: true
                    smooth: true
                }
            }
        }
    }
}
