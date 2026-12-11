import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import DJSoftware

ColumnLayout {
    id: root
    required property var appWindow
    required property var browser
    signal settingsRequested()
    signal autoPlayRequested()
    spacing: 0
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
        width: Math.min(UiTheme.px(460), root.width - 2 * UiTheme.space6)
        contentHeight: routeExplanation.implicitHeight
        implicitHeight: contentHeight + topPadding + bottomPadding
            + implicitHeaderHeight + implicitFooterHeight + 2 * spacing
        contentItem: Item {
            Text {
                id: routeExplanation
                width: routeDialog.width - routeDialog.leftPadding - routeDialog.rightPadding
                color: UiTheme.textSecondary
                font.family: UiTheme.uiFontFamily
                font.pixelSize: UiTheme.fontBody
                wrapMode: Text.WordWrap
                text: routeDialog.dual
                    ? qsTr("Dual Deck uses the performance mixer, including channel faders, crossfader and headphone assignments. Other routed decks may become audible. Playback positions are unchanged.")
                    : qsTr("Single Deck sends only Deck A to the preparation output. Other decks continue silently and visible-list Auto Play is disabled.")
            }
        }
        onAccepted: {
            root.appWindow.libraryDualDeck = dual
            root.appWindow.libraryBrowserExpanded = false
            if (settingsManager)
                settingsManager.setUiState("libraryDeckLayout", dual ? "dual" : "single")
        }
    }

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
            waveformZoom: root.appWindow.waveformZoom
        }
    }

    Control {
        id: splitter
        readonly property real maxDeckHeight: Math.max(260, Math.min(520, root.appWindow.height - 270))
        readonly property real deckHeight: Math.min(maxDeckHeight, root.appWindow.libraryDeckHeight)
        visible: player.dual && !player.expanded
        Layout.fillWidth: true
        Layout.preferredHeight: 8
        focusPolicy: Qt.TabFocus
        Accessible.name: qsTr("Resize Library deck area")
        function resizeTo(value) {
            root.appWindow.libraryDeckHeight = Math.round(Math.max(260, Math.min(maxDeckHeight, value)))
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
                    splitter.resizeTo(startHeight + mapToItem(root, 0, mouse.y).y - startY)
            }
            onReleased: splitter.save()
            onDoubleClicked: { splitter.resizeTo(308); splitter.save() }
        }
    }
}
