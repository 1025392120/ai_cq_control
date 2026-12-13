import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import QtQuick.Window 2.15

ApplicationWindow {
    id: root

    // width: 1026
    // height: 621
    width: (Screen.width) * 0.55 // 占据屏幕90%宽度
    height: (Screen.height) * 0.55 // 占据屏幕90%高度
    minimumWidth: 650
    minimumHeight: 400

    visible: true
    title: qsTr("GameCenter 控制中心")

    // ==========================================
    // 无边框透明窗口
    // ==========================================
    flags: Qt.Window
           | Qt.FramelessWindowHint
           | Qt.WindowMinMaxButtonsHint

    color: "transparent"

    // ==========================================
    // 全局配置
    // ==========================================

    property int currentPage: 0
    readonly property var visibleNavigationItems: {
        var pages = gameController.navigationPages
        var visible = gameController.visibleNavigationPages
        return pages.filter(function(page) { return visible.indexOf(page.id) >= 0 })
    }
    readonly property int navigationIndex: {
        for (var i = 0; i < visibleNavigationItems.length; ++i) {
            if (visibleNavigationItems[i].pageIndex === currentPage)
                return i
        }
        return -1
    }

    function ensureVisiblePage() {
        for (var i = 0; i < visibleNavigationItems.length; ++i) {
            if (visibleNavigationItems[i].pageIndex === currentPage)
                return
        }
        currentPage = visibleNavigationItems.length ? visibleNavigationItems[0].pageIndex : -1
    }

    function activateNavigation(index) {
        if (index >= 0 && index < visibleNavigationItems.length) {
            currentPage = visibleNavigationItems[index].pageIndex
            var button = navigationBar.itemAt(index)
            if (button)
                button.forceActiveFocus()
        }
    }

    onVisibleNavigationItemsChanged: ensureVisiblePage()
    Component.onCompleted: ensureVisiblePage()

    readonly property color mainBackgroundColor: "#F2F7F9"
    readonly property color mainBorderColor: "#D5E4E9"

    readonly property real mainBorderWidth: 1
    readonly property real mainRadius: 12

    readonly property bool isMaximized:
        root.visibility === Window.Maximized

    // 标题栏高度：窗口总高度 5%
    readonly property real titleBarHeight:root.height*0.05
        // 46

    // 导航栏高度：窗口总高度 10%
    readonly property real navigationHeight:root.height*0.08
        // 60

    // 窗口尺寸缩放比例
    readonly property real widthScale:
        root.width / 760

    readonly property real heightScale:
        root.height / 460

    readonly property real uiScale:
        Math.min(widthScale, heightScale)

    // 导航标签尺寸
    readonly property real tabWidth:
        root.width * 0.16

    readonly property real tabHeight:
        root.navigationHeight * 0.65

    readonly property real tabSpacing:
        root.width * 0.015

    // 窗口控制按钮宽度
    readonly property real windowButtonWidth:
        root.width * 0.063

    // 字体尺寸
    readonly property int titleFontSize:
        17

    readonly property int tabFontSize:
        13

    // ==========================================
    // 窗口操作
    // ==========================================
    function toggleMaximized() {
        if (root.isMaximized) {
            root.showNormal()
        } else {
            root.showMaximized()
        }
    }

    // ==========================================
    // 主窗口背景
    // ==========================================
    Rectangle {
        id: mainBackground

        anchors.fill: parent

        color: root.mainBackgroundColor

        radius: root.isMaximized
                ? 0
                : root.mainRadius

        border.color: root.mainBorderColor

        border.width: root.isMaximized
                      ? 0
                      : root.mainBorderWidth

        clip: true

        // ======================================
        // 主布局
        // ======================================
        ColumnLayout {
            id: mainLayout

            anchors.fill: parent

            anchors.margins: root.isMaximized
                             ? 0
                             : root.mainBorderWidth

            spacing: 0

            // ==================================
            // 顶部渐变标题栏
            // ==================================
            Rectangle {
                id: titleBar

                Layout.fillWidth: true
                Layout.preferredHeight: root.titleBarHeight

                // 普通窗口时顶部圆角
                radius: root.isMaximized
                        ? 0
                        : root.mainRadius

                gradient: Gradient {
                    orientation: Gradient.Horizontal

                    GradientStop {
                        position: 0.0
                        color: "#12ACBC"
                    }

                    GradientStop {
                        position: 1.0
                        color: "#12B89C"
                    }
                }

                // 用渐变矩形覆盖标题栏底部圆角
                // 使标题栏仅顶部保留圆角
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom

                    height: Math.min(
                        titleBar.height,
                        root.mainRadius
                    )

                    gradient: Gradient {
                        orientation: Gradient.Horizontal

                        GradientStop {
                            position: 0.0
                            color: "#12ACBC"
                        }

                        GradientStop {
                            position: 1.0
                            color: "#12B89C"
                        }
                    }
                }

                // ==================================
                // 标题栏拖动
                // ==================================
                MouseArea {
                    id: titleDragArea

                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton

                    onPressed: {
                        if (!root.isMaximized) {
                            root.startSystemMove()
                        }
                    }

                    onDoubleClicked: {
                        root.toggleMaximized()
                    }
                }

                // ==================================
                // 标题文字
                // ==================================
                Text {
                    anchors.centerIn: parent

                    text: qsTr("GameCenter 控制中心")

                    color: "#FFFFFF"

                    font.pixelSize: root.titleFontSize
                    font.family: "Microsoft YaHei"

                    verticalAlignment: Text.AlignVCenter
                }

                // ==================================
                // 窗口控制按钮
                // ==================================
                Row {
                    id: windowButtonRow

                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom

                    spacing: 0

                    Button {
                        id: settingsButton
                        objectName: "settingsButton"
                        width: root.windowButtonWidth
                        height: titleBar.height
                        Accessible.name: qsTr("设置")
                        hoverEnabled: true
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("设置")
                        onClicked: settingsPopup.open()

                        contentItem: Item {
                            Image {
                                anchors.centerIn: parent
                                width: Math.max(16, Math.min(24, titleBar.height * 0.55))
                                height: width
                                source: "qrc:/icons/settings.svg"
                                sourceSize.width: width
                                sourceSize.height: height
                            }
                        }

                        background: Rectangle {
                            color: settingsButton.hovered ? "#33000000" : "transparent"
                        }
                    }

                    Item {
                        width: 8
                        height: titleBar.height
                    }

                    // ------------------------------
                    // 最小化按钮
                    // ------------------------------
                    Button {
                        id: minimizeButton
                        objectName: "minimizeButton"

                        width: root.windowButtonWidth
                        height: titleBar.height

                        onClicked: {
                            root.showMinimized()
                        }

                        contentItem: Text {
                            text: "−"

                            font.pixelSize: Math.max(
                                12,
                                titleBar.height * 0.65
                            )

                            color: "#FFFFFF"

                            horizontalAlignment:
                                Text.AlignHCenter

                            verticalAlignment:
                                Text.AlignVCenter
                        }

                        background: Rectangle {
                            color: minimizeButton.hovered
                                   ? "#33000000"
                                   : "transparent"
                        }
                    }

                    // ------------------------------
                    // 最大化 / 还原按钮
                    // ------------------------------
                    Button {
                        id: maximizeButton

                        width: root.windowButtonWidth
                        height: titleBar.height

                        onClicked: {
                            root.toggleMaximized()
                        }

                        contentItem: Item {
                            Rectangle {
                                anchors.centerIn: parent

                                width: Math.max(
                                    10,
                                    titleBar.height * 0.48
                                )

                                height: width * 0.90

                                radius: Math.max(
                                    1,
                                    root.uiScale * 2
                                )

                                color: "transparent"

                                border.color: "#FFFFFF"

                                border.width: Math.max(
                                    1,
                                    root.uiScale * 1.5
                                )
                            }
                        }

                        background: Rectangle {
                            color: maximizeButton.hovered
                                   ? "#33000000"
                                   : "transparent"
                        }
                    }

                    // ------------------------------
                    // 关闭按钮
                    // ------------------------------
                    Button {
                        id: closeButton

                        width: root.windowButtonWidth
                        height: titleBar.height

                        onClicked: {
                            root.close()
                        }

                        contentItem: Text {
                            text: "×"

                            font.pixelSize: Math.max(
                                16,
                                titleBar.height * 0.90
                            )

                            color: "#FFFFFF"

                            horizontalAlignment:
                                Text.AlignHCenter

                            verticalAlignment:
                                Text.AlignVCenter
                        }

                        background: Rectangle {
                            color: closeButton.hovered
                                   ? "#E81123"
                                   : "transparent"
                        }
                    }
                }
            }

            // ==================================
            // 导航栏
            // ==================================
            Rectangle {
                id: navigationContainer

                Layout.fillWidth: true
                visible: root.visibleNavigationItems.length > 0

                // 导航栏高度为窗口高度的 10%
                Layout.preferredHeight:root.navigationHeight

                color: root.mainBackgroundColor

                // 底部分隔线
                Rectangle {
                    anchors.bottom: parent.bottom

                    width: parent.width

                    height: Math.max(
                        1,
                        root.uiScale
                    )

                    color: "#D9DEE6"
                }

                // ==================================
                // 导航标签
                // ==================================
                Flickable {
                    id: navigationScroller
                    anchors.fill: parent
                    clip: true
                    contentWidth: navigationBar.x + navigationBar.width + root.width * 0.026
                    contentHeight: height
                    boundsBehavior: Flickable.StopAtBounds
                    flickableDirection: Flickable.HorizontalFlick

                    ScrollBar.horizontal: ScrollBar {
                        policy: ScrollBar.AsNeeded
                    }

                    TabBar {
                        id: navigationBar
                        objectName: "navigationBar"
                        x: root.width * 0.026
                        y: (navigationScroller.height - height) / 2
                        width: root.tabWidth * count + root.tabSpacing * Math.max(0, count - 1)
                        height: root.tabHeight
                        spacing: root.tabSpacing
                        currentIndex: root.navigationIndex
                        background: Item {}

                        Repeater {
                            model: root.visibleNavigationItems

                            TabButton {
                                id: tab
                                objectName: "navigationTab" + modelData.pageIndex
                                readonly property int pageIndex: modelData.pageIndex
                                width: root.tabWidth
                                height: root.tabHeight
                                text: modelData.name
                                font.pixelSize: root.tabFontSize
                                onClicked: root.currentPage = pageIndex
                                Keys.onLeftPressed: root.activateNavigation(index - 1)
                                Keys.onRightPressed: root.activateNavigation(index + 1)

                                contentItem: Text {
                                    text: tab.text
                                    font: tab.font
                                    color: tab.checked ? "#FFFFFF" : "#52707B"
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }

                                background: Rectangle {
                                    radius: 9
                                    color: tab.checked ? "#13A59F" : tab.hovered ? "#E2F0F1" : "transparent"
                                    gradient: tab.checked ? selectedGradient : null
                                }
                            }
                        }
                    }
                }

                // 选中标签的渐变
                Gradient {
                    id: selectedGradient

                    orientation: Gradient.Horizontal

                    GradientStop {
                        position: 0.0
                        color: "#13A59F"
                    }

                    GradientStop {
                        position: 1.0
                        color: "#109BB6"
                    }
                }
            }

            // ==================================
            // 页面内容区域
            // ==================================
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 20
                Layout.rightMargin: 20
                Layout.topMargin: 12
                Layout.bottomMargin: 8
                spacing: 10

                AppLabel {
                    text: qsTr("当前选择版本")
                    font.bold: true
                }

                AppComboBox {
                    id: versionBox
                    objectName: "versionBox"
                    Layout.preferredWidth: 224
                    Layout.preferredHeight: 36
                    model: gameController.versions
                    textRole: "name"
                    currentIndex: gameController.versionIndex
                    enabled: !gameController.busy

                    background: Rectangle {
                        radius: 8
                        color: gameController.versionSelectionStatus === 2 ? "#E8F7EF"
                            : versionBox.enabled ? "#FFFFFF" : "#EDF3F4"
                        border.width: versionBox.visualFocus || versionBox.popup.visible ? 2 : 1
                        border.color: gameController.versionSelectionStatus === 2 ? "#17A34A"
                            : versionBox.visualFocus || versionBox.popup.visible ? "#13A4AA" : "#D4E4E8"
                    }

                    delegate: ItemDelegate {
                        width: versionBox.width - 10
                        height: 36
                        text: modelData.name
                        enabled: modelData.selectable
                        highlighted: versionBox.highlightedIndex === index
                        font.family: "Microsoft YaHei UI"
                        font.pixelSize: 13
                        contentItem: Text {
                            text: modelData.name
                            font: parent.font
                            color: parent.enabled ? "#355865" : "#A1B3BA"
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        background: Rectangle {
                            radius: 6
                            color: parent.highlighted || parent.hovered ? "#E3F5F1" : "transparent"
                        }
                        ToolTip.visible: hovered && !!modelData.details
                        ToolTip.text: modelData.details || ""
                    }
                    onActivated: {
                        gameController.selectVersion(index)
                        currentIndex = gameController.versionIndex
                    }
                }

                AppButton {
                    objectName: "refreshVersions"
                    text: qsTr("刷新版本")
                    Layout.preferredHeight: 36
                    enabled: !gameController.busy
                    onClicked: gameController.reloadVersions()
                }

                StatusIndicator {
                    objectName: "versionSelectionIndicator"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 36
                    visible: gameController.versionSelectionStatus !== 0
                    status: gameController.versionSelectionStatus
                    statusMessage: status === 1 ? qsTr("正在处理版本…")
                        : status === 2 ? qsTr("路径替换成功")
                        : gameController.pathResults.length > 0 ? qsTr("存在路径替换失败") : qsTr("选择版本失败")
                    statusDetails: gameController.pathResults.length > 0
                        ? qsTr("详细结果请查看“路径替换功能”。") : gameController.versionSelectionMessage
                }

                AppLabel {
                    Layout.fillWidth: true
                    visible: gameController.versionMessage.length > 0 && gameController.versionSelectionStatus === 0
                    text: qsTr("版本配置读取失败")
                    color: "#DC291C"
                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        ToolTip.visible: containsMouse
                        ToolTip.text: gameController.versionMessage
                    }
                }

                Item { Layout.fillWidth: true; visible: gameController.versionMessage.length === 0 && gameController.versionSelectionStatus === 0 }
            }

            AppLabel {
                objectName: "pathConfigurationNotice"
                Layout.fillWidth: true
                Layout.leftMargin: 20
                Layout.rightMargin: 20
                Layout.bottomMargin: 6
                visible: gameController.pathConfigurationMessage.length > 0
                text: gameController.pathConfigurationMessage.split("\n")[0]
                color: "#BA455A"
                elide: Text.ElideRight
            }

            Item {
                id: pageContainer

                Layout.fillWidth: true
                Layout.fillHeight: true

                clip: true
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 12
                    color: "#FFFFFF"
                    radius: 12
                    border.color: "#E1EBEF"
                }

                StackLayout {
                    id: pageStack

                    anchors.fill: parent
                    anchors.margins: 12

                    currentIndex: root.currentPage

                    // 启动游戏页面
                    GameStartPage {
                        id: gameStartPage
                        objectName: "gameStartPage"
                    }

                    ServerIdInstallPage { objectName: "serverIdInstallPage" }

                    PatchManagementPage { objectName: "patchManagementPage" }

                    PathReplacementPage { objectName: "pathReplacementPage" }

                    // 假人配置页面
                    DummyConfigPage {
                        id: dummyConfigPage
                        objectName: "dummyConfigPage"
                    }
                }

                AppLabel {
                    objectName: "emptyNavigationMessage"
                    anchors.centerIn: parent
                    width: Math.max(0, parent.width - 40)
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    visible: root.visibleNavigationItems.length === 0
                    text: qsTr("尚未选择显示的功能，请点击右上角齿轮，在设置中勾选导航功能。")
                }

                // 页面切换动画
                SequentialAnimation {
                    id: pageSwitchAnimation

                    NumberAnimation {
                        target: pageStack

                        property: "opacity"

                        from: 0.35
                        to: 1.0

                        duration: 220

                        easing.type:
                            Easing.OutCubic
                    }
                }
            }
        }
    }

    // ==========================================
    // 页面切换监听
    // ==========================================
    Connections {
        target: gameController

        function onSelectionChanged() {
            versionBox.currentIndex = gameController.versionIndex
        }

        function onVersionClientStarted(message) {
            resultDialog.showMessage(qsTr("版本启动成功"), message, 1)
        }
    }

    CustomMessageDialog {
        id: resultDialog
        objectName: "resultDialog"
        parent: Overlay.overlay
    }

    SettingsPopup {
        id: settingsPopup
        parent: Overlay.overlay
        controller: gameController
    }

    onClosing: {
        if (gameController.fileOperation)
            close.accepted = false
    }


    onCurrentPageChanged: {
        pageSwitchAnimation.restart()
    }
}
