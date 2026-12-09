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
            objectName: "librarySourceUsb"
            text: qsTr("USB")
            Accessible.name: qsTr("USB Devices")
            iconKind: "usb"
            checked: !!rail.browser.workspacePhysicalSourceId
            onClicked: devicesMenu.popup()

            Controls.Menu {
                id: devicesMenu
                Instantiator {
                    model: rail.browser.workspaceUsbDevices
                    onObjectAdded: (index, item) => devicesMenu.insertItem(index, item)
                    onObjectRemoved: (index, item) => devicesMenu.removeItem(item)
                    Controls.MenuItem {
                        required property var modelData
                        required property int index
                        text: modelData.name + (modelData.libraryAvailable
                            ? (modelData.libraryType === "rekordboxDeviceLibraryPlus"
                                ? qsTr(" · OneLibrary") : qsTr(" · RB Device Library"))
                            : qsTr(" · Library unavailable")) + (rail.browser.workspaceUsbDevices.some(
                                other => other.id !== modelData.id && other.name === modelData.name)
                                    ? qsTr(" (USB %1)").arg(index + 1) : "")
                        enabled: modelData.ready && modelData.libraryAvailable
                        checkable: true
                        checked: rail.browser.workspacePhysicalSourceId === modelData.id
                        onTriggered: rail.browser.openWorkspaceProvider(modelData.id)
                    }
                }
                Controls.MenuItem {
                    text: rail.browser.workspaceUsbDevices.length ? qsTr("Manage USB devices…") : qsTr("No USB devices · Open Source…")
                    onTriggered: window.openLibrarySourceView()
                }
            }
        }
        LibraryTile {
            id: filesTile
            destination: "files"
            objectName: "libraryRailFiles"
            text: qsTr("Dateien")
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
            text: qsTr("Prüfen")
            Accessible.name: qsTr("Sammlung prüfen")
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
                text: qsTr("Exportiere eine Playlist mit Songs für den Player oder importiere einen RB-USB-Stick in die lokale Sammlung.")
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
                text: qsTr("Playlist auf RB USB exportieren…")
                variant: "primary"
                enabled: rail.browser.workspaceCanExport && rail.browser.rbUsbExporterAvailable
                onClicked: {
                    syncDialog.close()
                    rail.browser.openRbUsbExport()
                }
            }
            Controls.Label {
                Layout.fillWidth: true
                visible: !rail.browser.rbUsbExporterAvailable
                wrapMode: Text.WordWrap
                text: qsTr("Dieser Build enthält den direkten Player-Export noch nicht.")
            }
            Button {
                text: qsTr("RB USB importieren…")
                enabled: rail.browser.canImportRbUsb
                onClicked: {
                    syncDialog.close()
                    rail.browser.openRbUsbImport()
                }
            }
            Button {
                text: qsTr("Playlist als RB XML exportieren…")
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
