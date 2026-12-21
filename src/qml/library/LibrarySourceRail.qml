import QtQuick
import QtQml.Models
import QtQuick.Controls as Controls
import QtQuick.Layouts
import DJSoftware

Rectangle {
    id: rail
    objectName: "librarySourceRail"
    required property var browser
    property alias filesTile: filesTile
    property alias streamingTile: streamingTile
    property alias healthTile: healthTile
    readonly property real tileHeight: Math.max(40, Math.min(width, Math.floor(height / (rbLibraryTile.visible ? 7 : 6))))

    Layout.minimumWidth: UiTheme.sourceTileSide
    Layout.preferredWidth: UiTheme.sourceTileSide
    Layout.maximumWidth: UiTheme.sourceTileSide
    Layout.fillHeight: true
    color: UiTheme.navigationSurface

    component LibraryTile: NavigationTile {
            id: tile
            emphasisColor: UiTheme.textPrimary
            property string destination: ""
            width: rail.width
            height: rail.tileHeight
            cursorHighlighted: destination !== "" && rail.browser.focusedPanel === "sidebar"
                && rail.browser.sidebarCursorActive
                && rail.browser.sidebarCursorIndex === rail.browser.sidebarIndexForTab(destination)
            Controls.ToolTip.visible: hovered
            Controls.ToolTip.text: Accessible.name
            function reveal() {
                if (y < railFlick.contentY)
                    railFlick.contentY = y
                else if (y + height > railFlick.contentY + railFlick.height)
                    railFlick.contentY = y + height - railFlick.height
            }
            onActiveFocusChanged: if (activeFocus) reveal()
            onCursorHighlightedChanged: if (cursorHighlighted) reveal()
    }

    Flickable {
        id: railFlick
        anchors.fill: parent
        anchors.bottomMargin: drives.height
        contentHeight: tiles.height
        clip: true
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds
    Column {
        id: tiles
        width: rail.width
        LibraryTile {
            objectName: "librarySourceLocal"
            text: qsTr("Local")
            Accessible.name: qsTr("BrockDJ Library")
            iconKind: "library"
            checked: rail.browser.workspaceCollectionActive
            onClicked: rail.browser.openWorkspaceCollection()
        }
        LibraryTile {
            id: rbLibraryTile
            objectName: "libraryRailRbLibrary"
            visible: !!rail.browser.workspaceLocalRb || rail.browser.workspaceLocalRbActive
            text: qsTr("RB Library")
            Accessible.name: qsTr("Local rekordbox Library")
            iconKind: "disc"
            checked: rail.browser.workspaceLocalRbActive
            onClicked: if (!rail.browser.openWorkspaceProvider("local-rb"))
                window.openLibrarySourceView()
        }
        LibraryTile {
            id: filesTile
            destination: "files"
            objectName: "libraryRailFiles"
            text: qsTr("Files")
            Accessible.name: text
            iconKind: "folder"
            checked: rail.browser.activeTab === "files"
            onClicked: rail.browser.openWorkspaceUtility(destination)
        }
        LibraryTile {
            id: streamingTile
            destination: "streaming"
            objectName: "libraryRailStreaming"
            text: qsTr("Stream")
            Accessible.name: qsTr("Streaming")
            iconKind: "streaming"
            checked: rail.browser.activeTab === "streaming"
            onClicked: rail.browser.openWorkspaceUtility(destination)
        }
        LibraryTile {
            id: healthTile
            destination: "health"
            objectName: "libraryRailHealth"
            text: qsTr("Check")
            Accessible.name: qsTr("Check collection")
            iconKind: "collectionCheck"
            checked: rail.browser.activeTab === "health"
            onClicked: rail.browser.openWorkspaceUtility(destination)
        }
        LibraryTile {
            objectName: "librarySyncManager"
            text: qsTr("Sync")
            Accessible.name: qsTr("Sync Manager")
            iconKind: "sync"
            onClicked: syncDialog.open()
        }
        }
    }

    NavigationTile {
        id: drives
        objectName: "libraryDrivesToggle"
        anchors.bottom: parent.bottom
        width: rail.width
        height: rail.tileHeight
        text: qsTr("Drives")
        Accessible.name: text
        iconKind: "usb"
        emphasisColor: UiTheme.textPrimary
        checked: rail.browser.drivesOpen
        onClicked: rail.browser.drivesOpen = !rail.browser.drivesOpen
        UiIcon {
            anchors.right: parent.right
            anchors.rightMargin: 2
            y: Math.round((parent.height - height) / 2) - 7
            width: 14
            height: width
            kind: drives.checked ? "chevronLeft" : "chevronRight"
            ink: drives.labelColor
        }
    }

    Controls.Dialog {
        id: syncDialog
        title: qsTr("Sync Manager")
        modal: true
        parent: Controls.Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(parent.width - 32, 440)
        standardButtons: Controls.Dialog.Close
        contentItem: ColumnLayout {
            Controls.Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: qsTr("Export a playlist with songs for the player, or import an RB USB drive into the local collection.")
            }
            Controls.Label {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                elide: Text.ElideRight
                text: rail.browser.workspaceCanExport
                    ? qsTr("BrockDJ Library → %1").arg(rail.browser.currentPlaylistName)
                    : qsTr("Select a playlist in Collection to export it.")
            }
            Button {
                text: qsTr("Export playlist to USB…")
                variant: "primary"
                enabled: rail.browser.workspaceCanExport && rail.browser.usbExporterAvailable
                onClicked: {
                    syncDialog.close()
                    rail.browser.openRbUsbExport()
                }
            }
            Controls.Label {
                Layout.fillWidth: true
                visible: !rail.browser.usbExporterAvailable
                wrapMode: Text.WordWrap
                text: qsTr("This build does not include direct player export yet.")
            }
            Button {
                text: qsTr("Import RB USB…")
                enabled: rail.browser.canImportRbUsb
                onClicked: {
                    syncDialog.close()
                    rail.browser.openRbUsbImport()
                }
            }
            Button {
                text: qsTr("Export playlist as RB XML…")
                enabled: rail.browser.workspaceCanExport
                onClicked: {
                    syncDialog.close()
                    rail.browser.openRbPlaylistExport()
                }
            }
            Button {
                text: qsTr("Export playlist file…")
                enabled: rail.browser.workspaceCanExport
                onClicked: {
                    syncDialog.close()
                    rail.browser.openWorkspacePlaylistExport()
                }
            }
        }
    }

    Rectangle {
        anchors.right: parent.right
        height: parent.height
        width: UiTheme.dividerWidth
        color: UiTheme.borderSubtle
    }
}
