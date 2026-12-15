import QtQuick 2.15

Item {
    id: root
    objectName: "guideFocusFrame"
    property real pulse: 0
    property bool animating: visible

    NumberAnimation on pulse {
        from: 0
        to: 1
        duration: 1600
        loops: Animation.Infinite
        running: root.animating
    }

    Repeater {
        model: 3
        Rectangle {
            readonly property real expansion: (root.pulse + index / 3) % 1
            x: -16 * expansion
            y: x
            width: root.width - x * 2
            height: root.height - y * 2
            radius: 10 + 8 * expansion
            color: "transparent"
            border.width: 2
            border.color: "#15CDB5"
            opacity: 0.65 * (1 - expansion)
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: 10
        color: "transparent"
        border.width: 3
        border.color: "#15CDB5"
        SequentialAnimation on border.color {
            loops: Animation.Infinite
            running: root.animating
            ColorAnimation { to: "#E9B34C"; duration: 800 }
            ColorAnimation { to: "#15CDB5"; duration: 800 }
        }
    }
}
