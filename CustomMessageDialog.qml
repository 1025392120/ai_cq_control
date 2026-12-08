
import QtQuick 2.15
import QtQuick.Controls 2.15
//使用方式：
//单按钮：
// CustomMessageDialog {
//     id: dialog
//     parent: Overlay.overlay

//     buttonCount: 1
//     dialogTitle: "提示"
//     message: "GameCenter 启动成功！"
// }
//打开：
//dialog.open()
//动态传参：
//dialog.showMessage("提示", "GameCenter 启动成功！", 1)
//
//双按钮：
// CustomMessageDialog {
//     id: confirmDialog
//     parent: Overlay.overlay

//     buttonCount: 2

//     dialogTitle: "提示"
//     message: "确定关闭当前窗口吗？"

//     onConfirmed: {
//         console.log("用户点击确定")
//     }

//     onCancelled: {
//         console.log("用户点击取消")
//     }
// }
//打开：confirmDialog.open()
Popup {
    id: root

    // ==========================================
    // 外部配置属性
    // ==========================================

    // 弹窗标题
    property string dialogTitle: qsTr("提示")

    // 弹窗内容，由外部传入
    property string message: ""

    // 按钮数量：1 或 2
    property int buttonCount: 1

    // 按钮文字
    property string confirmText: qsTr("确定")
    property string cancelText: qsTr("取消")

    // 外观配置
    property color titleBarColor: "#109499"
    property color contentColor: "#FFFFFF"
    property color buttonColor: "#109499"
    property color messageColor: "#47606D"

    property int titleBarHeight: 42
    property int buttonWidth: 136
    property int buttonHeight: 44

    // 按钮点击信号
    signal confirmed()
    signal cancelled()

    // ==========================================
    // 弹窗尺寸及行为
    // ==========================================
    width: Math.min(545, parent ? parent.width - 32 : 545)
    height: 245

    x: parent ? (parent.width - width) / 2 : 0
    y: parent ? (parent.height - height) / 2 : 0

    modal: true
    focus: true
    padding: 0

    closePolicy: Popup.NoAutoClose

    Overlay.modal: Rectangle {
        color: "#66000000"
    }

    background: Rectangle {
        color: root.contentColor
        radius: 10

        border.color: "#D6DFEA"
        border.width: 1
    }

    // ==========================================
    // 弹窗主体
    // ==========================================
    contentItem: Item {
        id: dialogContent

        // 顶部标题栏
        Rectangle {
            id: titleBar

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top

            height: root.titleBarHeight
            color: root.titleBarColor

            Text {
                anchors.centerIn: parent

                text: root.dialogTitle
                color: "#FFFFFF"

                font.pixelSize: 14
                font.family: "Microsoft YaHei"
            }

            // 右上角关闭按钮
            Button {
                id: closeButton

                width: 38
                height: parent.height

                anchors.right: parent.right
                anchors.top: parent.top

                onClicked: {
                    root.close()
                    root.cancelled()
                }

                contentItem: Text {
                    text: "×"
                    color: "#FFFFFF"
                    font.pixelSize: 26

                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }

                background: Rectangle {
                    color: closeButton.hovered
                           ? "#778496"
                           : "transparent"
                }
            }
        }

        // ======================================
        // 中间提示文字
        // ======================================
        Item {
            id: messageContainer

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: titleBar.bottom
            anchors.bottom: buttonContainer.top

            anchors.leftMargin: 25
            anchors.rightMargin: 25

            Text {
                id: messageText

                anchors.centerIn: parent

                width: parent.width

                text: root.message
                color: root.messageColor

                font.pixelSize: 15
                font.family: "Microsoft YaHei"

                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter

                wrapMode: Text.WordWrap
                elide: Text.ElideRight
                maximumLineCount: 5
            }
        }

        // ======================================
        // 底部按钮区域
        // ======================================
        Item {
            id: buttonContainer

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom

            height: 94

            Row {
                id: buttonRow

                anchors.horizontalCenter: parent.horizontalCenter
                anchors.verticalCenter: parent.verticalCenter

                spacing: root.buttonCount === 2 ? 20 : 0

                // 确定按钮
                Button {
                    id: confirmButton

                    width: root.buttonWidth
                    height: root.buttonHeight

                    text: root.confirmText

                    onClicked: {
                        root.close()
                        root.confirmed()
                    }

                    contentItem: Text {
                        text: confirmButton.text

                        color: "#FFFFFF"
                        font.pixelSize: 17

                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        radius: 6

                        color: confirmButton.down
                               ? "#087E84"
                               : confirmButton.hovered
                                 ? "#0CA5AB"
                                 : root.buttonColor
                    }
                }

                // 取消按钮
                Button {
                    id: cancelButton

                    visible: root.buttonCount === 2

                    width: visible ? root.buttonWidth : 0
                    height: root.buttonHeight

                    text: root.cancelText

                    onClicked: {
                        root.close()
                        root.cancelled()
                    }

                    contentItem: Text {
                        text: cancelButton.text

                        color: "#FFFFFF"
                        font.pixelSize: 17

                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        radius: 6

                        color: cancelButton.down
                               ? "#087E84"
                               : cancelButton.hovered
                                 ? "#0CA5AB"
                                 : root.buttonColor
                    }
                }
            }
        }
    }

    // ==========================================
    // 对外提供显示接口
    // ==========================================
    function showMessage(title, text, count) {
        dialogTitle = title
        message = text
        buttonCount = count === 2 ? 2 : 1

        open()
    }
}


