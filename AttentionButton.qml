import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Window 2.15

Button {
    id: control
    property url iconSource
    property color topColor: "#4569CF"
    property color bottomColor: "#6541AE"
    property color accentColor: "#C9E8FF"
    property int effectDelay: 0
    property real shinePosition: -0.5
    property real glowOpacity: 0.35
    readonly property bool effectsActive: enabled && visible && Window.window !== null
        && Window.window.visible && Window.window.visibility !== Window.Minimized

    implicitWidth: 108
    implicitHeight: 40
    padding: 0
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.name: text
    scale: down ? 0.96 : hovered ? 1.025 : 1
    opacity: enabled ? 1 : 0.5
    Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
    ToolTip.visible: hovered && !down
    ToolTip.text: text
    onPressed: particles.burst()

    SequentialAnimation on shinePosition {
        running: control.effectsActive
        loops: Animation.Infinite
        PauseAnimation { duration: control.effectDelay }
        NumberAnimation { from: -0.5; to: 1.5; duration: 2400; easing.type: Easing.InOutSine }
        PauseAnimation { duration: 900 }
    }
    SequentialAnimation on glowOpacity {
        running: control.effectsActive
        loops: Animation.Infinite
        NumberAnimation { to: 0.85; duration: 1100; easing.type: Easing.InOutSine }
        NumberAnimation { to: 0.35; duration: 1100; easing.type: Easing.InOutSine }
    }

    background: Item {
        Rectangle {
            x: 0
            y: 6
            width: parent.width
            height: parent.height - 10
            radius: 9
            color: "#2D123655"
        }
        Rectangle {
            id: face
            anchors.fill: parent
            anchors.topMargin: 4
            anchors.bottomMargin: 6
            radius: 8
            gradient: Gradient {
                GradientStop { position: 0; color: control.topColor }
                GradientStop { position: 1; color: control.bottomColor }
            }
            border.width: control.visualFocus ? 2 : 1
            border.color: control.visualFocus ? "#FFFFFF" : control.accentColor

            Item {
                anchors.fill: parent
                clip: true
                Rectangle {
                    x: control.shinePosition * parent.width - width / 2
                    y: -parent.height / 2
                    width: 30
                    height: parent.height * 2
                    rotation: 22
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0; color: "#00FFFFFF" }
                        GradientStop { position: 0.5; color: "#45FFFFFF" }
                        GradientStop { position: 1; color: "#00FFFFFF" }
                    }
                }
                ButtonParticles {
                    id: particles
                    anchors.fill: parent
                    active: control.effectsActive
                    emphasized: control.hovered || control.down
                    tint: control.accentColor
                }
            }
            Rectangle {
                anchors.fill: parent
                radius: parent.radius
                color: control.down ? "#26000000" : "#FFFFFF"
                opacity: control.down ? 1 : control.hovered ? 0.16 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } }
            }
        }
        Rectangle {
            anchors.fill: face
            anchors.margins: -1
            radius: 9
            color: "transparent"
            border.color: control.accentColor
            border.width: 1
            opacity: control.hovered ? 1 : control.glowOpacity
        }
    }

    contentItem: Item {
        Row {
            anchors.centerIn: parent
            anchors.verticalCenterOffset: -1
            spacing: 6
            Image {
                width: 19
                height: 21
                anchors.verticalCenter: parent.verticalCenter
                source: control.iconSource
                sourceSize.width: 24
                sourceSize.height: 28
                fillMode: Image.PreserveAspectFit
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: control.text
                color: "#FFFFFF"
                font.family: "Microsoft YaHei UI"
                font.pixelSize: 13
                font.weight: Font.DemiBold
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.NoButton
        cursorShape: Qt.PointingHandCursor
    }
}
