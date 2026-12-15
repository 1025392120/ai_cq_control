import QtQuick 2.15

Canvas {
    id: root
    objectName: "guideAttentionArrow"
    property point startPoint
    property point endPoint
    property real movement: 0
    property bool animating: visible
    onStartPointChanged: requestPaint()
    onEndPointChanged: requestPaint()
    onMovementChanged: requestPaint()

    SequentialAnimation on movement {
        loops: Animation.Infinite
        running: root.animating
        NumberAnimation { to: 6; duration: 600; easing.type: Easing.InOutSine }
        NumberAnimation { to: 0; duration: 600; easing.type: Easing.InOutSine }
    }

    onPaint: {
        var context = getContext("2d")
        context.clearRect(0, 0, width, height)
        var angle = Math.atan2(endPoint.y - startPoint.y, endPoint.x - startPoint.x)
        var endX = endPoint.x + Math.cos(angle) * movement
        var endY = endPoint.y + Math.sin(angle) * movement
        context.strokeStyle = "#087E84"
        context.fillStyle = "#087E84"
        context.lineWidth = 3
        context.lineCap = "round"
        context.beginPath()
        context.moveTo(startPoint.x + Math.cos(angle) * movement, startPoint.y + Math.sin(angle) * movement)
        context.lineTo(endX, endY)
        context.stroke()
        context.beginPath()
        context.moveTo(endX, endY)
        context.lineTo(endX - 11 * Math.cos(angle - Math.PI / 6), endY - 11 * Math.sin(angle - Math.PI / 6))
        context.lineTo(endX - 11 * Math.cos(angle + Math.PI / 6), endY - 11 * Math.sin(angle + Math.PI / 6))
        context.closePath()
        context.fill()
    }
}
