import QtQuick 2.15
import QtQuick.Controls 2.15
import QtGraphicalEffects 1.15

Popup {
    id: root
    objectName: "usageGuideOverlay"
    property var controller
    property Item sceneItem
    property Item targetItem
    property rect focusRect: Qt.rect(0, 0, 0, 0)
    readonly property bool boardOnRight: width - focusRect.x - focusRect.width >= focusRect.x
    readonly property real sideSpace: boardOnRight ? width - focusRect.x - focusRect.width : focusRect.x
    width: parent ? parent.width : 0
    height: parent ? parent.height : 0
    padding: 0
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape
    background: null
    onOpened: updateTarget()
    onClosed: {
        if (controller && controller.active) controller.defer()
    }

    function updateTarget() {
        if (!targetItem || !visible) return
        var position = targetItem.mapToItem(surface, 0, 0)
        var left = Math.max(0, position.x - 6)
        var top = Math.max(0, position.y - 6)
        var right = Math.min(width, position.x + targetItem.width + 6)
        var bottom = Math.min(height, position.y + targetItem.height + 6)
        focusRect = Qt.rect(left, top, Math.max(0, right - left), Math.max(0, bottom - top))
    }

    Connections {
        target: root.controller
        function onActiveChanged() {
            if (root.controller.active) root.open()
            else root.close()
        }
    }
    Timer {
        interval: 32
        repeat: true
        running: root.visible
        onTriggered: root.updateTarget()
    }

    contentItem: Item {
        id: surface

        // 只采样主页面，避免把引导层自身再次采样造成递归渲染。
        ShaderEffectSource {
            id: sceneTexture
            objectName: "guideSceneTexture"
            anchors.fill: parent
            sourceItem: root.sceneItem
            live: root.visible
            visible: false
        }
        Item {
            id: glass
            anchors.fill: parent
            visible: false
            FastBlur {
                objectName: "guideFrostedBlur"
                anchors.fill: parent
                source: sceneTexture
                radius: 28
            }
            Rectangle {
                anchors.fill: parent
                color: "#75DCE7EC"
            }
        }
        Item {
            id: outsideMask
            anchors.fill: parent
            visible: false
            Rectangle { width: parent.width; height: root.focusRect.y; color: "white" }
            Rectangle {
                y: root.focusRect.y + root.focusRect.height
                width: parent.width
                height: Math.max(0, parent.height - y)
                color: "white"
            }
            Rectangle { y: root.focusRect.y; width: root.focusRect.x; height: root.focusRect.height; color: "white" }
            Rectangle {
                x: root.focusRect.x + root.focusRect.width
                y: root.focusRect.y
                width: Math.max(0, parent.width - x)
                height: root.focusRect.height
                color: "white"
            }
        }
        OpacityMask {
            objectName: "guideFrostedMask"
            anchors.fill: parent
            source: glass
            maskSource: outsideMask
        }

        // 包括透明框选区域也拦截输入，真实控件不会收到模拟点击、滚轮或拖动。
        MouseArea {
            objectName: "guideInputShield"
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: wheel.accepted = true
        }
        GuideFocusFrame {
            x: root.focusRect.x
            y: root.focusRect.y
            width: root.focusRect.width
            height: root.focusRect.height
            animating: root.visible
        }
        GuideAttentionArrow {
            anchors.fill: parent
            animating: root.visible
            startPoint: Qt.point(root.boardOnRight ? root.focusRect.x + root.focusRect.width + 8 : root.focusRect.x - 8,
                                 root.focusRect.y + root.focusRect.height / 2)
            endPoint: Qt.point(root.boardOnRight ? board.x - 8 : board.x + board.width + 8,
                               Math.max(board.y + 28, Math.min(board.y + board.height - 28,
                                   root.focusRect.y + root.focusRect.height / 2)))
        }
        UsageGuideBoard {
            id: board
            controller: root.controller
            width: Math.min(440, Math.max(180, root.sideSpace - 52))
            height: Math.min(620, Math.max(0, root.height - 32))
            x: root.boardOnRight ? root.focusRect.x + root.focusRect.width + 36 : root.focusRect.x - width - 36
            y: Math.max(16, Math.min(root.height - height - 16,
                                   root.focusRect.y + root.focusRect.height / 2 - height / 2))
        }
    }
}
