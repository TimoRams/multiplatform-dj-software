import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import DJSoftware

Item {
    id: root
    implicitHeight: stack.implicitHeight
    required property var appWindow
    required property var browser
    signal settingsRequested()
    signal autoPlayRequested()
    visible: appWindow.libraryWorkspaceActive

    function togglePlayback() {
        if (!routeDialog.visible)
            player.togglePlayback()
    }

    function requestLayout(dual) {
        if (dual === appWindow.libraryDualDeck)
            appWindow.libraryBrowserExpanded = false
        else {
            routeDialog.dual = dual
            routeDialog.open()
        }
    }

    UiDialog {
        id: routeDialog
        objectName: "libraryRouteDialog"
        property bool dual: false
        title: qsTr("Change Library audio route?")
        modal: true
        parent: Overlay.overlay
        anchors.centerIn: parent
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: Math.min(UiTheme.px(460), root.appWindow.width - 2 * UiTheme.space6)
        contentItem: Text {
            color: UiTheme.textSecondary
            font.family: UiTheme.uiFontFamily
            font.pixelSize: UiTheme.fontBody
            wrapMode: Text.WordWrap
            text: routeDialog.dual
                ? qsTr("Dual Deck uses the performance mixer, including channel faders, crossfader and headphone assignments. Other routed decks may become audible. Playback positions are unchanged.")
                : qsTr("Single Deck sends only Deck A to the preparation output. Other decks continue silently and visible-list Auto Play is disabled.")
        }
        onAccepted: {
            root.appWindow.libraryDualDeck = dual
            root.appWindow.libraryBrowserExpanded = false
            if (settingsManager)
                settingsManager.setUiState("libraryDeckLayout", dual ? "dual" : "single")
        }
    }

    ColumnLayout {
    id: stack
    anchors.fill: parent
    spacing: 0

    LibraryWorkspaceHeader {
        id: player
        Layout.fillWidth: true
        browser: root.browser
        deck: root.appWindow.workspaceDeck
        waveformZoom: root.appWindow.waveformZoom
        dual: root.appWindow.libraryDualDeck
        expanded: root.appWindow.libraryBrowserExpanded || root.appWindow.sourcePageActive
        sourceOpen: root.appWindow.sourcePageActive
        onSourceRequested: root.appWindow.toggleLibrarySourceView()
        dualDeckHeight: Math.round(splitter.deckHeight / 2)
        rightReserve: crossfader.visible ? crossfader.width + player.panelGap : 0
        onPerformanceRequested: root.appWindow.selectWorkspace("performance")
        onSettingsRequested: root.settingsRequested()
        onAutoPlayRequested: root.autoPlayRequested()
        onDeckLayoutRequested: dual => root.requestLayout(dual)
        onExpandRequested: root.appWindow.libraryBrowserExpanded = !root.appWindow.libraryBrowserExpanded
    }

    Loader {
        Layout.fillWidth: true
        Layout.preferredHeight: active ? splitter.deckHeight - player.dualDeckHeight : 0
        active: root.visible && !player.expanded && player.dual
        visible: active
        sourceComponent: LibraryWorkspaceHeader {
            objectName: "libraryWorkspaceDeckB"
            browser: root.browser
            deck: typeof deckB !== "undefined" ? deckB : null
            deckLetter: "B"
            dual: true
            rightReserve: crossfader.visible ? crossfader.width + player.panelGap : 0
            waveformZoom: root.appWindow.waveformZoom
        }
    }

    Control {
        id: splitter
        readonly property real minDeckHeight: 320
        readonly property real maxDeckHeight: Math.max(minDeckHeight, Math.min(520, root.appWindow.height - 270))
        readonly property real deckHeight: Math.max(minDeckHeight, Math.min(maxDeckHeight, root.appWindow.libraryDeckHeight))
        visible: !player.expanded
        Layout.fillWidth: true
        Layout.preferredHeight: 8
        focusPolicy: Qt.TabFocus
        Accessible.name: qsTr("Resize Library deck area")
        function resizeTo(value) {
            root.appWindow.libraryDeckHeight = Math.round(Math.max(minDeckHeight, Math.min(maxDeckHeight, value)))
        }
        function save() {
            if (settingsManager)
                settingsManager.setUiState("libraryDeckHeight", String(root.appWindow.libraryDeckHeight))
        }
        Keys.onUpPressed: { resizeTo(deckHeight - 16); save() }
        Keys.onDownPressed: { resizeTo(deckHeight + 16); save() }
        background: Rectangle {
            color: UiTheme.surfaceInset
            Rectangle {
                anchors.centerIn: parent
                width: 32
                height: 2
                color: splitterMouse.containsMouse || splitter.activeFocus ? UiTheme.focus : UiTheme.borderStrong
            }
        }
        MouseArea {
            id: splitterMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.SplitVCursor
            property real startY
            property real startHeight
            onPressed: mouse => {
                startY = mapToItem(root, 0, mouse.y).y
                startHeight = splitter.deckHeight
            }
            onPositionChanged: mouse => {
                if (pressed)
                    splitter.resizeTo(startHeight + (mapToItem(root, 0, mouse.y).y - startY) * (player.dual ? 1 : 2))
            }
            onReleased: splitter.save()
            onDoubleClicked: { splitter.resizeTo(320); splitter.save() }
        }
    }
    }

    // Crossfader across both decks (Dual Deck uses the performance mixer).
    Rectangle {
        id: crossfader
        objectName: "libraryCrossfader"
        readonly property var mixer: typeof mixerControl !== "undefined" ? mixerControl : null
        readonly property real position: mixer && mixer.crossfaderState ? mixer.crossfaderState.position : 0
        readonly property bool locked: !!mixer && mixer.crossfaderLocked === true
        visible: player.dual && !player.expanded && !!mixer
        width: 36
        anchors.right: parent.right
        anchors.rightMargin: UiTheme.space4
        y: UiTheme.toolbarHeight + player.panelGap
        height: Math.max(0, splitter.y - UiTheme.space3 - y)
        radius: UiTheme.cardRadius
        color: UiTheme.surface
        border.color: UiTheme.borderSubtle

        Text {
            anchors.top: parent.top
            anchors.topMargin: 6
            anchors.horizontalCenter: parent.horizontalCenter
            text: "A"
            color: UiTheme.deckColor("A")
            font.family: UiTheme.uiFontFamily
            font.pixelSize: UiTheme.fontMetadata
            font.weight: Font.DemiBold
        }
        Text {
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            anchors.horizontalCenter: parent.horizontalCenter
            text: "B"
            color: UiTheme.deckColor("B")
            font.family: UiTheme.uiFontFamily
            font.pixelSize: UiTheme.fontMetadata
            font.weight: Font.DemiBold
        }
        Slider {
            id: fader
            objectName: "libraryCrossfaderSlider"
            orientation: Qt.Vertical
            anchors.fill: parent
            anchors.topMargin: 24
            anchors.bottomMargin: 24
            enabled: !crossfader.locked
            // Vertical sliders put `from` at the bottom, so B (+1) sits at the
            // bottom and A (-1) on top.
            from: 1
            to: -1
            value: crossfader.position
            stepSize: 0.005
            Accessible.name: qsTr("Crossfader")
            onMoved: crossfader.mixer.setCrossfaderPosition(value)
            // Double click to centre.
            TapHandler {
                acceptedButtons: Qt.LeftButton
                onDoubleTapped: if (crossfader.mixer && !crossfader.locked) crossfader.mixer.setCrossfaderPosition(0)
            }
            background: Item {
                x: fader.leftPadding + fader.availableWidth / 2 - width / 2
                y: fader.topPadding
                width: 4
                height: fader.availableHeight
                Rectangle {
                    anchors.fill: parent
                    radius: 2
                    color: UiTheme.faderTrack
                }
                Rectangle {
                    // Centre mark
                    anchors.centerIn: parent
                    width: 12
                    height: 1
                    color: UiTheme.borderStrong
                }
            }
            handle: Rectangle {
                x: fader.leftPadding + fader.availableWidth / 2 - width / 2
                y: fader.topPadding + fader.visualPosition * (fader.availableHeight - height)
                width: 26
                height: 14
                radius: 3
                color: fader.pressed ? UiTheme.borderHover : UiTheme.textSecondary
                border.color: UiTheme.borderStrong
            }
        }
    }
}
