import QtQuick
import QtQuick.Layouts
import DJSoftware

Rectangle {
    id: rail
    objectName: "librarySourceRail"
    required property var browser

    Layout.minimumWidth: UiTheme.sourceTileSide
    Layout.preferredWidth: UiTheme.sourceTileSide
    Layout.maximumWidth: UiTheme.sourceTileSide
    Layout.fillHeight: true
    color: UiTheme.navigationSurface

    Column {
        width: parent.width

        NavigationTile {
            objectName: "librarySourceLocal"
            width: rail.width
            height: width
            text: qsTr("Local")
            iconKind: "computer"
            checked: rail.browser.activeTab !== "usb"
            onClicked: rail.browser.selectLibrarySource(false)
        }
        NavigationTile {
            objectName: "librarySourceUsb"
            width: rail.width
            height: width
            text: qsTr("USB")
            iconKind: "usb"
            checked: rail.browser.activeTab === "usb"
            onClicked: rail.browser.selectLibrarySource(true)
        }
    }

    Rectangle {
        anchors.right: parent.right
        height: parent.height
        width: UiTheme.dividerWidth
        color: UiTheme.borderSubtle
    }
}
