import QtQuick
import DJSoftware
import "." as Kit

Kit.Button {
    id: tile
    required property string iconKind
    property bool cursorHighlighted: false
    property color emphasisColor: UiTheme.blue
    implicitWidth: UiTheme.sourceTileSide
    implicitHeight: implicitWidth
    hoverEnabled: true
    padding: 0
    leftPadding: 0
    rightPadding: 0

    background: Kit.ControlFrame {
        radius: 0
        focused: tile.visualFocus
        color: tile.cursorHighlighted ? UiTheme.browserSelectionSurface
             : UiTheme.controlFill("segment", tile.enabled, tile.emphasized,
                                   tile.hovered, tile.down, UiTheme.productAccent)
        border.color: focused ? UiTheme.focus : UiTheme.browserSelectionAccent
        border.width: focused || tile.cursorHighlighted ? UiTheme.dividerWidth : 0

        Rectangle {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: UiTheme.space1
            height: parent.height - 2 * UiTheme.space3
            visible: tile.emphasized
            color: tile.emphasisColor
        }
    }

    contentItem: Item {
        Column {
            anchors.centerIn: parent
            width: parent.width
            spacing: UiTheme.space1
            UiIcon {
                anchors.horizontalCenter: parent.horizontalCenter
                kind: tile.iconKind
                ink: tile.emphasized ? tile.emphasisColor : tile.labelColor
                width: UiTheme.iconNormal
                height: width
            }
            Text {
                width: parent.width - 2 * UiTheme.space1
                anchors.horizontalCenter: parent.horizontalCenter
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
                text: tile.text
                color: tile.labelColor
                font.family: UiTheme.uiFontFamily
                font.pixelSize: UiTheme.fontMetadata
                font.weight: Font.DemiBold
            }
        }
    }
}
