import QtQuick 2.15
import QtQuick.Controls 2.15

ComboBox {
    id: control
    implicitHeight: 36
    implicitWidth: 220
    leftPadding: 12
    rightPadding: 30
    hoverEnabled: true
    font.family: "Microsoft YaHei UI"
    font.pixelSize: 13
    contentItem: Text {
        text: control.displayText
        font: control.font
        color: control.enabled ? "#254F5B" : "#97ADB5"
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    indicator: Text {
        x: control.width - width - 12
        anchors.verticalCenter: parent.verticalCenter
        text: control.popup.visible ? "⌃" : "⌄"
        font.pixelSize: 20
        color: control.enabled ? "#109499" : "#9CB0B7"
    }
    background: Rectangle {
        color: control.enabled ? "#FFFFFF" : "#EDF3F4"
        radius: 8
        border.width: control.visualFocus || control.popup.visible ? 2 : 1
        border.color: control.visualFocus || control.popup.visible ? "#13A4AA"
            : control.hovered ? "#95CBCB" : "#D4E4E8"
    }
    popup: Popup {
        y: control.height + 6
        width: control.width
        padding: 5
        implicitHeight: Math.min(contentItem.implicitHeight + 10, 270)
        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: control.popup.visible ? control.delegateModel : null
            currentIndex: control.highlightedIndex
            ScrollIndicator.vertical: ScrollIndicator {}
        }
        background: Rectangle {
            color: "#FFFFFF"
            radius: 10
            border.color: "#D4E4E8"
        }
    }
}
