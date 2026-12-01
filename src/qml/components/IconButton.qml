import QtQuick
import DJSoftware
import "." as Kit

Kit.Button {
    id: control
    required property string glyph
    leftPadding: text.length > 0 ? UiTheme.controlPadding : 0
    rightPadding: leftPadding
    implicitWidth: text.length > 0 ? contentItem.implicitWidth + leftPadding + rightPadding : implicitHeight
    contentItem: Item {
        implicitWidth: symbol.width + (label.visible ? UiTheme.space4 + label.implicitWidth : 0)
        implicitHeight: Math.max(symbol.height, label.implicitHeight)

        UiIcon {
            id: symbol
            kind: control.glyph
            ink: control.labelColor
            width: control.density === "compact" ? UiTheme.iconSmall : UiTheme.controlIcon
            height: width
            x: label.visible ? Math.max(0, Math.round((parent.width - parent.implicitWidth) / 2))
                             : Math.round((parent.width - width) / 2)
            anchors.verticalCenter: parent.verticalCenter
        }

        Text {
            id: label
            visible: control.text.length > 0
            text: control.text
            color: control.labelColor
            font.family: UiTheme.uiFontFamily
            font.pixelSize: control.sp(control.labelSize)
            font.weight: control.emphasized ? Font.DemiBold : Font.Medium
            anchors.left: symbol.right
            anchors.leftMargin: UiTheme.space4
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            elide: Text.ElideRight
        }
    }
}
